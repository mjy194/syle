#include <cstddef>
#include <new>
#include "vmm.hpp"

#include "support/busy_scope.hpp"

namespace syle {

    namespace {
        alignas(vmm) constinit std::byte management_storage[sizeof(vmm)]{};
        constinit vmm *management_instance{};
#ifdef SYLE_MULTI_VM
        constexpr uint64_t secondary_base = UINT64_C(1) << 62;
        alignas(vmm) constinit std::byte secondary_storage[sizeof(vmm)]{};
        constinit vmm *secondary_instance{};
#endif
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
                         const hv_instance_resources *resources, void *resource_context) noexcept {
        if (_manager_closed || _phase != HV_INSTANCE_EMPTY || _transitioning || _hv._resources_owned ||
            _hv._service_registered || !owner || !backend || !backend->prepare || !backend->start || !backend->stop ||
            !backend->release || (resources && (!resources->acquire || !resources->release)))
            return false;
        uint64_t generation = _vm._state.generation;
#ifdef SYLE_MULTI_VM
        if (this == secondary_instance && !generation)
            generation = secondary_base;
#endif
        _vm.initialize(owner, backend, context);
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
            uint64_t profile = argument;
#ifdef SYLE_RUNTIME_SMP
            if ((argument >> SYLE_GUEST_CREATE_VCPU_SHIFT) > SYLE_GUEST_MAX_VCPUS)
                return -SYLE_GUEST_EINVAL;
            profile = argument & SYLE_GUEST_CREATE_PROFILE_MASK;
#endif
            bool valid_profile = profile == SYLE_GUEST_BOOT_PROFILE;
#ifdef SYLE_NESTED_VMX
            valid_profile |= profile == SYLE_GUEST_NESTED_BOOT_PROFILE;
#endif
            if (handle || !valid_profile)
                return -SYLE_GUEST_EINVAL;
#ifdef SYLE_MULTI_VM
            if (this == secondary_instance && argument != SYLE_GUEST_BOOT_PROFILE)
                return -SYLE_GUEST_EINVAL;
            if (this == management_instance && _vm._state.generation >= secondary_base - 1)
                return -SYLE_GUEST_EEXHAUSTED;
#endif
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

#ifdef SYLE_MULTI_VM
    namespace {
        struct round_step {
            vmm *machine{};
            uint64_t handle{};
            uint64_t operation{SYLE_GUEST_STEP};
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
        struct management_pair {
            enum class phase : uint8_t { disabled, enabled, draining, closing } state{};
            bool busy{}, primary_registered{}, secondary_registered{};
            bool secondary_first{};
            vmm *preparing{};
            round_executor execute{};
            void *context{};
            bool (*drain)(void *) noexcept {};
            round_step steps[2]{};

            int64_t disable() noexcept {
                if (state != phase::closing) state = phase::draining;
                if (secondary_registered) {
                    const auto rc = secondary_instance->disable();
                    if (rc) return rc;
                }
                const auto rc = management().disable();
                if (!rc && state != phase::closing) state = phase::disabled;
                return rc;
            }

            int64_t enable() noexcept {
                if (state == phase::closing) return -SYLE_GUEST_EPERM;
                if (state == phase::draining) return -SYLE_GUEST_EQUARANTINED;
                if (state == phase::enabled) return 0;
                auto rc = management().enable();
                if (!rc && secondary_registered) rc = secondary_instance->enable();
                if (rc) {
                    if (rc != -SYLE_GUEST_EQUARANTINED) return rc;
                    const auto rollback = disable();
                    return rollback ? rollback : rc;
                }
                state = phase::enabled;
                return 0;
            }

            int64_t exit() noexcept {
                state = phase::closing;
                if (secondary_registered) {
                    const auto rc = secondary_instance->exit_manager();
                    if (rc) return rc;
                    secondary_registered = false;
                }
                execute = nullptr;
                drain = nullptr;
                context = nullptr;
                return management().exit_manager();
            }

            int64_t round(uint64_t primary, uint64_t secondary) noexcept {
                if (!primary || primary >= secondary_base || secondary <= secondary_base || secondary > INT64_MAX)
                    return -SYLE_GUEST_EINVAL;
                if (!secondary_registered) return -SYLE_GUEST_ENOTSUP;
                const auto a = management().call(1, SYLE_GUEST_STATUS, primary, 0);
                if (a < 0) return a;
                const auto b = secondary_instance->call(1, SYLE_GUEST_STATUS, secondary, 0);
                if (b < 0) return b;
                if (a != SYLE_GUEST_RUNNING || b != SYLE_GUEST_RUNNING) return -SYLE_GUEST_ESTATE;

                steps[0] = {management_instance, primary};
                steps[1] = {secondary_instance, secondary};
                const bool first = secondary_first;
                secondary_first = !first;
                if (execute) {
                    // Failure may mean timeout. Neither receipt nor VM is safe
                    // to access again until the next management guard drains it.
                    if (!execute(context, first, round_step::run, &steps[0], &steps[1]))
                        return -SYLE_GUEST_EBACKEND;
                } else {
                    round_step::run(&steps[first]);
                    round_step::run(&steps[!first]);
                }
                for (const auto &step : steps) {
                    if (!step.claimed || step.duplicate) return -SYLE_GUEST_EBACKEND;
                    if (step.result < 0) return step.result;
                }
                return steps[0].result || steps[1].result ? SYLE_GUEST_POWERED_OFF : 0;
            }

            int64_t call(uint64_t op, uint64_t handle, uint64_t argument) noexcept {
                if (state == phase::closing) return -SYLE_GUEST_EPERM;
                if (state == phase::draining && op != SYLE_GUEST_STOP) return -SYLE_GUEST_EQUARANTINED;
                if (op == SYLE_GUEST_ROUND) return round(handle, argument);
                bool secondary = false;
                if (op == SYLE_GUEST_CREATE_SECONDARY) {
                    if (handle || argument != SYLE_GUEST_BOOT_PROFILE) return -SYLE_GUEST_EINVAL;
                    secondary = true;
                    op = SYLE_GUEST_CREATE;
                } else if (op == SYLE_GUEST_REAP_SECONDARY) {
                    if (handle || argument) return -SYLE_GUEST_EINVAL;
                    secondary = true;
                    op = SYLE_GUEST_REAP;
                } else if (op != SYLE_GUEST_CREATE && op != SYLE_GUEST_REAP) {
                    secondary = handle >= secondary_base;
                }
                if (secondary && !secondary_registered) return -SYLE_GUEST_ENOTSUP;
                auto &machine = secondary ? *secondary_instance : management();
                if (execute && secondary && (op == SYLE_GUEST_START || op == SYLE_GUEST_STEP)) {
                    if (argument) return -SYLE_GUEST_EINVAL;
                    const auto state = machine.call(1, SYLE_GUEST_STATUS, handle, 0);
                    if (state < 0) return state;
                    if (state == SYLE_GUEST_QUARANTINED) return -SYLE_GUEST_EQUARANTINED;
                    if ((op == SYLE_GUEST_STEP) != (state == SYLE_GUEST_RUNNING)) return -SYLE_GUEST_ESTATE;
                    steps[1] = {&machine, handle, op};
                    if (!execute(context, true, round_step::run, nullptr, &steps[1])) return -SYLE_GUEST_EBACKEND;
                    return steps[1].claimed && !steps[1].duplicate ? steps[1].result : -SYLE_GUEST_EBACKEND;
                }
                if (op == SYLE_GUEST_CREATE) preparing = &machine;
                const auto result = machine.call(1, op, handle, argument);
                preparing = nullptr;
                return result;
            }
        };
        constinit management_pair pair{};

        struct management_guard {
            const bool acquired = !__atomic_exchange_n(&pair.busy, true, __ATOMIC_ACQ_REL);
            const bool ready = acquired && (!pair.drain || pair.drain(pair.context));
            ~management_guard() noexcept {
                if (acquired) __atomic_store_n(&pair.busy, false, __ATOMIC_RELEASE);
            }
        };
    }

    vmm *register_secondary(const guest_backend &backend, void *context,
                            const hv_instance_resources &resources, void *resource_context) noexcept {
        management_guard guard;
        if (!guard.ready || !pair.primary_registered || pair.secondary_registered ||
            pair.state != management_pair::phase::disabled)
            return nullptr;
        if (!secondary_instance) secondary_instance = ::new (secondary_storage) vmm(1);
        if (!secondary_instance->initialize(1, &backend, context, &resources, resource_context)) return nullptr;
        pair.secondary_registered = true;
        return secondary_instance;
    }

    bool register_round_executor(round_executor execute, void *context, bool (*drain)(void *) noexcept) noexcept {
        management_guard guard;
        if (!guard.ready || !pair.secondary_registered || !execute || pair.execute ||
            pair.state == management_pair::phase::draining || pair.state == management_pair::phase::closing) return false;
        pair.execute = execute;
        pair.context = context;
        pair.drain = drain;
        return true;
    }
#endif

    static bool register_primary(const guest_backend *backend, void *context,
                                 const hv_instance_resources *resources, void *resource_context) noexcept {
#ifdef SYLE_MULTI_VM
        management_guard guard;
        if (!guard.ready || pair.state != management_pair::phase::disabled || pair.primary_registered) return false;
        pair.primary_registered = management().initialize(1, backend, context, resources, resource_context);
        return pair.primary_registered;
#else
        return management().initialize(1, backend, context, resources, resource_context);
#endif
    }

    vmm *register_machine(const guest_backend &backend, void *context,
                          const hv_instance_resources &resources, void *resource_context) noexcept {
        return register_primary(&backend, context, &resources, resource_context) ? &management() : nullptr;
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
#ifdef SYLE_MULTI_VM
    if (syle::pair.preparing)
        return syle::pair.preparing->register_service(service, context, hv_identity);
    syle::management_guard guard;
    if (!guard.ready || syle::pair.state == syle::management_pair::phase::draining ||
        syle::pair.state == syle::management_pair::phase::closing) return false;
#endif
    return syle::management().register_service(service, context, hv_identity);
}

extern "C" int64_t hv_enable(void) {
#ifdef SYLE_MULTI_VM
    syle::management_guard guard;
    return guard.ready ? syle::pair.enable() : -SYLE_GUEST_EBUSY;
#else
    return syle::management().enable();
#endif
}

extern "C" int64_t hv_disable(void) {
#ifdef SYLE_MULTI_VM
    syle::management_guard guard;
    return guard.ready ? syle::pair.disable() : -SYLE_GUEST_EBUSY;
#else
    return syle::management().disable();
#endif
}

extern "C" int64_t hv_management_call(uint64_t operation, uint64_t handle, uint64_t argument) {
#ifdef SYLE_MULTI_VM
    syle::management_guard guard;
    return guard.ready ? syle::pair.call(operation, handle, argument) : -SYLE_GUEST_EBUSY;
#else
    return syle::management().call(1, operation, handle, argument);
#endif
}

extern "C" int64_t hv_management_exit(void) {
#ifdef SYLE_MULTI_VM
    syle::management_guard guard;
    return guard.ready ? syle::pair.exit() : -SYLE_GUEST_EBUSY;
#else
    return syle::management().exit_manager();
#endif
}

extern "C" bool hv_management_powered_off(void) {
#ifdef SYLE_MULTI_VM
    syle::management_guard guard;
    if (!guard.ready || syle::pair.state != syle::management_pair::phase::enabled) return false;
#endif
    return syle::management().powered_off();
}
