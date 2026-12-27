#include <cstddef>
#include <new>
#include "vmm.hpp"

#include "support/busy_scope.hpp"

namespace syle {

    namespace {
        alignas(vmm) constinit std::byte management_storage[sizeof(vmm)]{};
        constinit vmm *management_instance{};
        constexpr uint64_t secondary_base = UINT64_C(1) << 62;
        constexpr uint64_t tertiary_base = UINT64_C(3) << 61;
        constexpr unsigned capacity = 3;
        alignas(vmm) constinit std::byte extra_storage[capacity - 1][sizeof(vmm)]{};
        constinit vmm *slots[capacity]{};
    }

    vmm::vmm(uint64_t bootstrap_manager) noexcept {
        _vm._state.manager = bootstrap_manager;
    }

    vmm::~vmm() noexcept {
        if (_phase != HV_INSTANCE_EMPTY || _transitioning || _draining_devices)
            __builtin_trap();
    }

    bool vmm::drain_devices_clear() noexcept {
        if (_devmgr.has_retained(0)) {
            detail::busy_scope drain_busy(_draining_devices);
            (void)_devmgr.reap(0);
        }
        return _devmgr.assigned_count(0) == 0 && !_devmgr.has_retained(0);
    }

    bool vmm::drain_memory_clear() noexcept {
        if (_memmgr.has_retained(0))
            (void)_memmgr.reap(0);
        return _memmgr.active_count(0) == 0 && !_memmgr.has_retained(0);
    }

    bool vmm::initialize(uint64_t owner, const guest_backend *backend, void *context,
                         const hv_instance_resources *resources, void *resource_context, width_admission admit) noexcept {
        if (_manager_closed || _phase != HV_INSTANCE_EMPTY || _transitioning || _hv._resources_owned ||
            _hv._service_registered || !owner || !backend || !backend->prepare || !backend->start || !backend->stop ||
            !backend->release || (resources && (!resources->acquire || !resources->release)))
            return false;
        uint64_t generation = _vm._state.generation;
        if (this == slots[1] && !generation)
            generation = secondary_base;
        if (this == slots[2] && !generation)
            generation = tertiary_base;
        _vm.initialize(owner, backend, context);
        _admit_width = admit;
        _vm._state.generation = generation;
        _hv._resources = resources ? *resources : hv_instance_resources{};
        _hv._resource_context = resource_context;
        _phase = HV_INSTANCE_DISABLED;
        return true;
    }

    int64_t vmm::enable() noexcept {
        if (_transitioning || _vm._state.busy)
            return -SYLE_GUEST_EBUSY;
        if (_phase == HV_INSTANCE_DRAINING)
            return -SYLE_GUEST_EQUARANTINED;
        if (_phase == HV_INSTANCE_EMPTY)
            return -SYLE_GUEST_ENOTSUP;
        if (_phase == HV_INSTANCE_ENABLED)
            return 0;
        if (_hv._resources.acquire) {
            int64_t result;
            {
                detail::busy_scope busy(_transitioning);
                result = _hv.acquire();
            }
            if (result) {
                _phase = HV_INSTANCE_DRAINING;
                return result;
            }
        }
        _phase = HV_INSTANCE_ENABLED;
        return 0;
    }

    int64_t vmm::disable_locked() noexcept {
        if (_phase == HV_INSTANCE_EMPTY || (_phase == HV_INSTANCE_DISABLED && !_hv._service_registered))
            return 0;
        _phase = HV_INSTANCE_DRAINING;
        // Quiesce/stop any running or previously stop-failed (quarantined) guest
        // before revoking passthrough devices so retries can always make progress.
        if (_vm._state.configured &&
            (_vm._state.state == SYLE_GUEST_RUNNING || _vm._state.state == SYLE_GUEST_QUARANTINED)) {
            const int64_t stop_rc = _vm.stop_for_drain();
            if (stop_rc)
                return stop_rc;
        }
        // DMA-before-release invariant: never invoke VM dispose/backend.release or reap
        // host memory while any passthrough device remains assigned or quarantined.
        if (!drain_devices_clear())
            return -SYLE_GUEST_EQUARANTINED;
        int64_t result = _vm.call(_vm._state.manager, SYLE_GUEST_REAP, 0, 0);
        if (!result) {
            for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i)
                if (_vm.cpu(i))
                    return -SYLE_GUEST_EQUARANTINED;
            if (!drain_memory_clear())
                return -SYLE_GUEST_EQUARANTINED;
        }
        if (!result)
            result = _hv.release();
        if (!result)
            _phase = HV_INSTANCE_DISABLED;
        return result;
    }

    int64_t vmm::disable() noexcept {
        detail::aperture_edit edit(&_vm._aperture_gate);
        if (!edit || _transitioning || _vm._state.busy)
            return -SYLE_GUEST_EBUSY;
        if (_phase == HV_INSTANCE_EMPTY || (_phase == HV_INSTANCE_DISABLED && !_hv._service_registered))
            return 0;
        detail::busy_scope busy(_transitioning);
        return disable_locked();
    }

    int64_t vmm::shutdown() noexcept {
        detail::aperture_edit edit(&_vm._aperture_gate);
        if (!edit || _transitioning || _vm._state.busy)
            return -SYLE_GUEST_EBUSY;
        detail::busy_scope busy(_transitioning);
        const auto result = disable_locked();
        if (result)
            return result;
        // A registered drain service may need another authenticated REAP.
        // Keep its manager and binding intact until the backend accepts shutdown.
        if (_hv.shutdown_backend() != hv_status::ok)
            return -SYLE_GUEST_EBUSY;
        uint64_t generation = _vm._state.generation;
        _vm._state = {};
        _vm._state.generation = generation;
        const auto hooks = _memory_hooks;
        _memory_hooks = {};
        if (hooks.on_unbind)
            hooks.on_unbind(hooks.context);
        if (!_vm.unbind_memory())
            __builtin_trap();
        if (hooks.on_destroy)
            hooks.on_destroy(hooks.context);
        _hv.reset();
        _phase = HV_INSTANCE_EMPTY;
        return 0;
    }

    int64_t vmm::call(uint64_t owner, uint64_t operation, uint64_t handle, uint64_t argument) noexcept {
        if (!owner || owner != _vm._state.manager)
            return -SYLE_GUEST_EPERM;
        const bool reconfigures = operation == SYLE_GUEST_CREATE || operation == SYLE_GUEST_DESTROY ||
                                  operation == SYLE_GUEST_REAP || operation == SYLE_GUEST_STOP;
        detail::aperture_edit edit(reconfigures ? &_vm._aperture_gate : nullptr);
        if (!edit || _transitioning || _vm._state.busy)
            return -SYLE_GUEST_EBUSY;
        if (_phase == HV_INSTANCE_DRAINING && operation != SYLE_GUEST_STOP)
            return -SYLE_GUEST_EQUARANTINED;
        if (_phase != HV_INSTANCE_ENABLED && !(_phase == HV_INSTANCE_DRAINING && operation == SYLE_GUEST_STOP))
            return -SYLE_GUEST_ENOTSUP;

        {
            // Serialize re-entrant management/operational calls across pre-drain and
            // synchronous device-reap callbacks, without blocking register_service()
            // inside backend.prepare() during _vm.call().
            detail::busy_scope pre_busy(_transitioning);

            // Validate all parameters/preconditions before triggering any side-effecting
            // stop or device-reap work, then enforce the shared device-ownership gate.
            if (operation == SYLE_GUEST_CREATE) {
            if (!guest_control_create_arg_valid(handle, argument) ||
                (this == slots[1] && (argument & SYLE_GUEST_CREATE_PROFILE_MASK) != SYLE_GUEST_BOOT_PROFILE) ||
                (_admit_width && !_admit_width(_vm._state.context, argument >> SYLE_GUEST_CREATE_VCPU_SHIFT)))
                return -SYLE_GUEST_EINVAL;
            if (this == slots[1] && _vm._state.generation >= tertiary_base - 1)
                return -SYLE_GUEST_EEXHAUSTED;
            if (this == management_instance && _vm._state.generation >= secondary_base - 1)
                return -SYLE_GUEST_EEXHAUSTED;
            if (!_vm._state.configured)
                return -SYLE_GUEST_ENOTSUP;
            if (_vm._state.state != SYLE_GUEST_EMPTY)
                return -SYLE_GUEST_EBUSY;
            if (_vm._state.generation == INT64_MAX)
                return -SYLE_GUEST_EEXHAUSTED;
            if (!drain_devices_clear())
                return -SYLE_GUEST_EQUARANTINED;
        } else if (operation == SYLE_GUEST_REAP) {
            if (handle || argument)
                return -SYLE_GUEST_EINVAL;
            if (!_vm._state.configured)
                return -SYLE_GUEST_ENOTSUP;
            if (_vm._state.state == SYLE_GUEST_RUNNING || _vm._state.state == SYLE_GUEST_QUARANTINED) {
                const int64_t stop_rc = _vm.stop_for_drain();
                if (stop_rc)
                    return stop_rc;
            }
            if (!drain_devices_clear())
                return -SYLE_GUEST_EQUARANTINED;
        } else if (operation == SYLE_GUEST_DESTROY) {
            if (argument)
                return -SYLE_GUEST_EINVAL;
            if (!_vm._state.configured)
                return -SYLE_GUEST_ENOTSUP;
            if (!handle || handle != _vm._state.handle || _vm._state.state == SYLE_GUEST_EMPTY)
                return -SYLE_GUEST_ENOENT;
            if (_vm._state.state == SYLE_GUEST_RUNNING || _vm._state.state == SYLE_GUEST_QUARANTINED) {
                const int64_t stop_rc = _vm.stop_for_drain();
                if (stop_rc)
                    return stop_rc;
            }
            if (!drain_devices_clear())
                return -SYLE_GUEST_EQUARANTINED;
            }
        }
        return _vm.call(owner, operation, handle, argument);
    }

    int64_t vmm::exit_manager() noexcept {
        if (_manager_closed)
            return -SYLE_GUEST_EPERM;
        int64_t result = shutdown();
        if (!result)
            _manager_closed = true;
        return result;
    }

    bool vmm::powered_off() const noexcept {
        return _phase == HV_INSTANCE_ENABLED && _vm._state.state == SYLE_GUEST_POWERED_OFF;
    }

    bool vmm::register_service(const hv_instance_service *service, void *context, const void **hv_identity) noexcept {
        if (!hv_identity || _manager_closed || _transitioning ||
            (_phase != HV_INSTANCE_ENABLED && _phase != HV_INSTANCE_DISABLED))
            return false;
        if (!_hv.register_service(service, context))
            return false;
        *hv_identity = &_hv;
        return true;
    }

}  // namespace syle

namespace syle {

    vmm &management() noexcept {
        if (!management_instance) {
            management_instance = ::new (management_storage) vmm(1);
        }
        return *management_instance;
    }

    namespace {
        struct round_step {
            vmm *machine{};
            uint64_t handle{};
            uint64_t operation{};
            int64_t result{};
            bool claimed{};
            bool duplicate{};

            static bool run(void *context) noexcept {
                auto &step = *static_cast<round_step *>(context);
                if (__atomic_exchange_n(&step.claimed, true, __ATOMIC_ACQ_REL)) {
                    __atomic_store_n(&step.duplicate, true, __ATOMIC_RELEASE);
                    return false;
                }
                step.result = step.machine->call(1, step.operation, step.handle, 0);
                return step.result >= 0;
            }
        };

        // Only the BSP admits management commands. Workers may call round_step::run
        // on different slots, but may never recursively admit another command.
        struct management_group {
            enum class phase : uint8_t { disabled, enabled, draining, closing } state{};
            bool busy{};
            unsigned registered{};
            vmm *preparing{};
            pool_executor execute{};
            void *arguments[capacity]{};
            round_executor legacy{};
            bool secondary_first{};
            void *context{};
            bool (*drain)(void *) noexcept {};
            round_step steps[capacity]{};

            int64_t disable() noexcept {
                if (state != phase::closing) state = phase::draining;
                for (unsigned i = registered; i; --i) {
                    const auto rc = slots[i - 1]->disable();
                    if (rc) return rc;
                }
                if (state != phase::closing) state = phase::disabled;
                return 0;
            }

            int64_t enable() noexcept {
                if (state == phase::closing) return -SYLE_GUEST_EPERM;
                if (state == phase::draining) return -SYLE_GUEST_EQUARANTINED;
                if (state == phase::enabled) return 0;
                if (!registered) return -SYLE_GUEST_ENOTSUP;
                for (unsigned i = 0; i < registered; ++i) {
                    const auto rc = slots[i]->enable();
                    if (!rc) continue;
                    const auto rollback = disable();
                    return rollback ? rollback : rc;
                }
                state = phase::enabled;
                return 0;
            }

            int64_t exit() noexcept {
                state = phase::closing;
                while (registered > 1) {
                    const auto rc = slots[registered - 1]->exit_manager();
                    if (rc) return rc;
                    --registered;
                }
                execute = nullptr;
                legacy = nullptr;
                drain = nullptr;
                context = nullptr;
                return management().exit_manager();
            }

            // An executor failure can leave a worker in flight. Do not inspect
            // or reuse any receipt until the next guard confirms retirement.
            int64_t dispatch(unsigned mask) noexcept {
                if (execute) {
                    for (unsigned i = 0; i < capacity; ++i)
                        arguments[i] = (mask & (1u << i)) ? &steps[i] : nullptr;
                    if (!execute(context, mask, round_step::run, arguments)) return -SYLE_GUEST_EBACKEND;
                } else if (legacy && mask == 2) {
                    if (!legacy(context, true, round_step::run, nullptr, &steps[1])) return -SYLE_GUEST_EBACKEND;
                } else if (mask == 3 && registered == 2) {
                    const bool first = secondary_first;
                    secondary_first = !first;
                    if (legacy) {
                        if (!legacy(context, first, round_step::run, &steps[0], &steps[1]))
                            return -SYLE_GUEST_EBACKEND;
                    } else {
                        round_step::run(&steps[first]);
                        round_step::run(&steps[!first]);
                    }
                } else return -SYLE_GUEST_ENOTSUP;
                int64_t result = 0;
                for (unsigned i = 0; i < capacity; ++i) {
                    if (!(mask & (1u << i))) continue;
                    const auto &step = steps[i];
                    if (!step.claimed || step.duplicate) return -SYLE_GUEST_EBACKEND;
                    if (step.result < 0) return step.result;
                    if (step.result) result = SYLE_GUEST_POWERED_OFF;
                }
                return result;
            }

            int64_t round_pool(uint64_t handle, uint64_t mask) noexcept {
                if (handle || !mask || mask >= (1u << capacity)) return -SYLE_GUEST_EINVAL;
                if (!execute) return -SYLE_GUEST_ENOTSUP;
                unsigned running = 0;
                for (unsigned i = 0; i < registered; ++i) {
                    const auto current = slots[i]->running_handle();
                    if (!current) continue;
                    running |= 1u << i;
                    steps[i] = {slots[i], current, SYLE_GUEST_STEP};
                }
                if (mask != running) return -SYLE_GUEST_ESTATE;
                return dispatch(running);
            }

            int64_t round(uint64_t primary, uint64_t secondary) noexcept {
                if (!primary || primary >= secondary_base || secondary <= secondary_base || secondary >= tertiary_base)
                    return -SYLE_GUEST_EINVAL;
                if (registered < 2) return -SYLE_GUEST_ENOTSUP;
                const auto a = slots[0]->call(1, SYLE_GUEST_STATUS, primary, 0);
                if (a < 0) return a;
                const auto b = slots[1]->call(1, SYLE_GUEST_STATUS, secondary, 0);
                if (b < 0) return b;
                if (a != SYLE_GUEST_RUNNING || b != SYLE_GUEST_RUNNING) return -SYLE_GUEST_ESTATE;
                steps[0] = {slots[0], primary, SYLE_GUEST_STEP};
                steps[1] = {slots[1], secondary, SYLE_GUEST_STEP};
                return dispatch(3);
            }

            int64_t call(uint64_t op, uint64_t handle, uint64_t argument) noexcept {
                if (state == phase::closing) return -SYLE_GUEST_EPERM;
                if (state == phase::draining && op != SYLE_GUEST_STOP) return -SYLE_GUEST_EQUARANTINED;
                if (op == SYLE_GUEST_ROUND) return round(handle, argument);
                unsigned index = 0;
                if (op == SYLE_GUEST_ROUND_POOL) return round_pool(handle, argument);
                if (op == SYLE_GUEST_CREATE_SLOT || op == SYLE_GUEST_REAP_SLOT) {
                    if (handle >= capacity || (op == SYLE_GUEST_REAP_SLOT && argument)) return -SYLE_GUEST_EINVAL;
                    index = static_cast<unsigned>(handle);
                    handle = 0;
                    op = op == SYLE_GUEST_CREATE_SLOT ? SYLE_GUEST_CREATE : SYLE_GUEST_REAP;
                } else if (op == SYLE_GUEST_CREATE_SECONDARY || op == SYLE_GUEST_REAP_SECONDARY ||
                           op == SYLE_GUEST_CREATE_TERTIARY || op == SYLE_GUEST_REAP_TERTIARY) {
                    const bool create = op == SYLE_GUEST_CREATE_SECONDARY || op == SYLE_GUEST_CREATE_TERTIARY;
                    if (handle || (!create && argument)) return -SYLE_GUEST_EINVAL;
                    index = op == SYLE_GUEST_CREATE_SECONDARY || op == SYLE_GUEST_REAP_SECONDARY ? 1 : 2;
                    op = create ? SYLE_GUEST_CREATE : SYLE_GUEST_REAP;
                } else if (op != SYLE_GUEST_CREATE && op != SYLE_GUEST_REAP) {
                    if (handle >= secondary_base) index = 1;
                    if (handle >= tertiary_base) index = 2;
                }
                if (index && index >= registered) return -SYLE_GUEST_ENOTSUP;
                auto &machine = index ? *slots[index] : management();
                if (op == SYLE_GUEST_START || op == SYLE_GUEST_STEP) {
                    if (!execute && registered <= 2 && (!legacy || !index))
                        return machine.call(1, op, handle, argument);
                    if (argument) return -SYLE_GUEST_EINVAL;
                    const auto status = machine.call(1, SYLE_GUEST_STATUS, handle, 0);
                    if (status < 0) return status;
                    if (status == SYLE_GUEST_QUARANTINED) return -SYLE_GUEST_EQUARANTINED;
                    if ((op == SYLE_GUEST_STEP) != (status == SYLE_GUEST_RUNNING)) return -SYLE_GUEST_ESTATE;
                    steps[index] = {&machine, handle, op};
                    return dispatch(1u << index);
                }
                if (op == SYLE_GUEST_CREATE) preparing = &machine;
                const auto result = machine.call(1, op, handle, argument);
                preparing = nullptr;
                return result;
            }
        };
        constinit management_group group{};

        struct management_guard {
            const bool acquired = !__atomic_exchange_n(&group.busy, true, __ATOMIC_ACQ_REL);
            const bool ready = acquired && (!group.drain || group.drain(group.context));
            ~management_guard() noexcept {
                if (acquired) __atomic_store_n(&group.busy, false, __ATOMIC_RELEASE);
            }
        };
    }

    static vmm *register_extra(unsigned index, const guest_backend &backend, void *context,
                               const hv_instance_resources &resources, void *resource_context, width_admission admit) noexcept {
        management_guard guard;
        if (!guard.ready || group.registered != index || group.execute || group.legacy ||
            group.state != management_group::phase::disabled)
            return nullptr;
        auto &slot = slots[index];
        if (!slot) slot = ::new (extra_storage[index - 1]) vmm(1);
        if (!slot->initialize(1, &backend, context, &resources, resource_context, admit)) return nullptr;
        ++group.registered;
        return slot;
    }

    vmm *register_secondary(const guest_backend &backend, void *context,
                            const hv_instance_resources &resources, void *resource_context, width_admission admit) noexcept {
        return register_extra(1, backend, context, resources, resource_context, admit);
    }

    vmm *register_tertiary(const guest_backend &backend, void *context,
                           const hv_instance_resources &resources, void *resource_context, width_admission admit) noexcept {
        return register_extra(2, backend, context, resources, resource_context, admit);
    }

    static bool install_executor(pool_executor pool, round_executor legacy, void *context,
                                 bool (*drain)(void *) noexcept) noexcept {
        management_guard guard;
        if (!guard.ready || !group.registered || group.execute || group.legacy ||
            group.state == management_group::phase::draining || group.state == management_group::phase::closing)
            return false;
        if (legacy && group.registered != 2) return false;
        group.execute = pool;
        group.legacy = legacy;
        group.context = context;
        group.drain = drain;
        return true;
    }

    bool register_pool_executor(pool_executor execute, void *context, bool (*drain)(void *) noexcept) noexcept {
        return execute && drain && install_executor(execute, nullptr, context, drain);
    }

    bool register_round_executor(round_executor execute, void *context, bool (*drain)(void *) noexcept) noexcept {
        return execute && install_executor(nullptr, execute, context, drain);
    }

    static bool register_primary(const guest_backend *backend, void *context,
                                 const hv_instance_resources *resources, void *resource_context,
                                 width_admission admit = nullptr) noexcept {
        management_guard guard;
        if (!guard.ready || group.state != management_group::phase::disabled || group.registered) return false;
        if (!management().initialize(1, backend, context, resources, resource_context, admit)) return false;
        slots[0] = management_instance;
        group.registered = 1;
        return true;
    }

    vmm *register_machine(const guest_backend &backend, void *context,
                          const hv_instance_resources &resources, void *resource_context, width_admission admit) noexcept {
        return register_primary(&backend, context, &resources, resource_context, admit) ? &management() : nullptr;
    }

}  // namespace syle

extern "C" bool hv_management_register(const guest_backend *backend, void *context,
                                       const hv_instance_resources *resources, void *resource_context) {
    return syle::register_primary(backend, context, resources, resource_context);
}

extern "C" bool hv_management_bind(const guest_backend *backend, void *context) {
    return hv_management_register(backend, context, nullptr, nullptr) && hv_enable() == 0;
}

extern "C" bool hv_management_register_service(const hv_instance_service *service, void *context,
                                               const void **hv_identity) {
    if (syle::group.preparing)
        return syle::group.preparing->register_service(service, context, hv_identity);
    syle::management_guard guard;
    if (!guard.ready || syle::group.state == syle::management_group::phase::draining ||
        syle::group.state == syle::management_group::phase::closing) return false;
    return syle::management().register_service(service, context, hv_identity);
}

extern "C" int64_t hv_enable(void) {
    syle::management_guard guard;
    return guard.ready ? syle::group.enable() : -SYLE_GUEST_EBUSY;
}

extern "C" int64_t hv_disable(void) {
    syle::management_guard guard;
    return guard.ready ? syle::group.disable() : -SYLE_GUEST_EBUSY;
}

extern "C" int64_t hv_management_call(uint64_t operation, uint64_t handle, uint64_t argument) {
    syle::management_guard guard;
    return guard.ready ? syle::group.call(operation, handle, argument) : -SYLE_GUEST_EBUSY;
}

extern "C" int64_t hv_management_exit(void) {
    syle::management_guard guard;
    return guard.ready ? syle::group.exit() : -SYLE_GUEST_EBUSY;
}

extern "C" bool hv_management_powered_off(void) {
    syle::management_guard guard;
    if (!guard.ready || syle::group.state != syle::management_group::phase::enabled) return false;
    return syle::management().powered_off();
}
