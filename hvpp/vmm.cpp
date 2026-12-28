#include <cstddef>
#include <new>

#include "vmm.hpp"
#include "support/busy_scope.hpp"

namespace vmm {

    namespace {
        constexpr uint64_t secondary_base = UINT64_C(1) << 62;
        constexpr uint64_t tertiary_base = UINT64_C(3) << 61;
        constexpr unsigned capacity = sched::slots;

        constexpr slot_policy kSlotPolicies[capacity]{
            {0u, secondary_base - 1u, false},
            {secondary_base, tertiary_base - 1u, true},
            {tertiary_base, static_cast<uint64_t>(INT64_MAX), false},
        };

        alignas(mgr) constinit std::byte management_storage[sizeof(mgr)]{};
        constinit mgr *management_instance{};
        alignas(mgr) constinit std::byte extra_storage[capacity - 1][sizeof(mgr)]{};
        constinit mgr *slots[capacity]{};
    }  // namespace

    mgr::mgr(uint64_t bootstrap_manager, slot_policy policy) noexcept
        : _slot_policy(policy), _manager(bootstrap_manager) {}

    mgr::~mgr() noexcept {
        if (_phase != HV_INSTANCE_EMPTY || _transitioning || _draining_devices || _op_busy ||
            _guest_state != SYLE_GUEST_EMPTY)
            __builtin_trap();
    }

    bool mgr::drain_devices_clear() noexcept {
        if (_admit.has_retained(0)) {
            syle::detail::busy_scope drain_busy(_draining_devices);
            (void)_admit.reap(0);
        }
        return _admit.assigned_count(0) == 0 && !_admit.has_retained(0);
    }

    bool mgr::drain_memory_clear() noexcept {
        if (_quota.has_retained(0))
            (void)_quota.reap(0);
        return _quota.active_count(0) == 0 && !_quota.has_retained(0);
    }

    bool mgr::initialize(uint64_t owner, const guest_backend *backend, void *context,
                         const hv_instance_resources *resources, void *resource_context,
                         width_admission admit) noexcept {
        if (_manager_closed || _phase != HV_INSTANCE_EMPTY || _transitioning || _op_busy ||
            _hv._resources_owned || _hv._service_registered || !owner || !backend || !backend->prepare ||
            !backend->start || !backend->stop || !backend->release ||
            (resources && (!resources->acquire || !resources->release)))
            return false;
        if (!_generation && _slot_policy.generation_base)
            _generation = _slot_policy.generation_base;
        _vm.reset_irq_topology();
        _vm.set_running(false);
        _backend = *backend;
        _backend_ctx = context;
        _manager = owner;
        _handle = 0;
        _guest_state = SYLE_GUEST_EMPTY;
        _quarantine = quarantine_stage::none;
        _configured = true;
        _admit_width = admit;
        _hv._resources = resources ? *resources : hv_instance_resources{};
        _hv._resource_context = resource_context;
        _phase = HV_INSTANCE_DISABLED;
        return true;
    }

    int64_t mgr::enable() noexcept {
        if (_transitioning || _op_busy)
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
                syle::detail::busy_scope busy(_transitioning);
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

    int64_t mgr::stop_locked(bool for_drain) noexcept {
        auto edit = _vm.acquire_aperture_edit();
        if (!edit)
            return -SYLE_GUEST_EBUSY;
        if (_guest_state == SYLE_GUEST_STOPPED)
            return 0;
        if (_guest_state == SYLE_GUEST_QUARANTINED &&
            (_quarantine == quarantine_stage::drain_retry || _quarantine == quarantine_stage::release_retry ||
             _quarantine == quarantine_stage::teardown_retry))
            return 0;
        const bool was_terminal =
            (_guest_state == SYLE_GUEST_QUARANTINED && _quarantine == quarantine_stage::terminal);
        if (_backend.stop(_backend_ctx)) {
            _guest_state = SYLE_GUEST_QUARANTINED;
            if (!was_terminal)
                _quarantine = quarantine_stage::stop_retry;
            return -SYLE_GUEST_EQUARANTINED;
        }
        _vm.request_cpu_stop();
        // 故障时钟不可恢复至 STOPPED，但不得永久阻塞后续 drain/dispose 回收路径。
        if (_vm.clock().failed()) {
            _vm.set_running(false);
            _guest_state = SYLE_GUEST_QUARANTINED;
            _quarantine = quarantine_stage::drain_retry;
            return for_drain ? 0 : -SYLE_GUEST_EQUARANTINED;
        }
        if (!_vm.pause_clock_for_stop()) {
            _vm.set_running(false);
            _guest_state = SYLE_GUEST_QUARANTINED;
            if (!was_terminal)
                _quarantine = _vm.clock().failed() ? quarantine_stage::drain_retry : quarantine_stage::stop_retry;
            return -SYLE_GUEST_EQUARANTINED;
        }
        _vm.set_running(false);
        if (was_terminal) {
            // 后端与时钟已停止，但 runtime gate 尚未确认关闭排空。
            _quarantine = quarantine_stage::drain_retry;
            return 0;
        }
        _quarantine = quarantine_stage::none;
        _guest_state = SYLE_GUEST_STOPPED;
        return 0;
    }

    int64_t mgr::stop_for_drain_locked() noexcept {
        if (_op_busy)
            return -SYLE_GUEST_EBUSY;
        syle::detail::busy_scope busy(_op_busy);
        if (!_configured || _guest_state == SYLE_GUEST_EMPTY)
            return 0;
        if (_guest_state == SYLE_GUEST_RUNNING || _guest_state == SYLE_GUEST_QUARANTINED)
            return stop_locked(true);
        return 0;
    }

    int64_t mgr::quiesce_locked() noexcept {
        if (_guest_state == SYLE_GUEST_QUARANTINED &&
            (_quarantine == quarantine_stage::release_retry || _quarantine == quarantine_stage::teardown_retry))
            return 0;
        if (!_vm.close_runtime_gate()) {
            _guest_state = SYLE_GUEST_QUARANTINED;
            if (_quarantine != quarantine_stage::drain_retry)
                _quarantine = quarantine_stage::terminal;
            return -SYLE_GUEST_EQUARANTINED;
        }
        if (_guest_state == SYLE_GUEST_RUNNING ||
            (_guest_state == SYLE_GUEST_QUARANTINED &&
             (_quarantine == quarantine_stage::stop_retry || _quarantine == quarantine_stage::terminal))) {
            if (_backend.stop(_backend_ctx)) {
                _guest_state = SYLE_GUEST_QUARANTINED;
                _quarantine = quarantine_stage::terminal;
                return -SYLE_GUEST_EQUARANTINED;
            }
            if (!_vm.clock().failed() && !_vm.pause_clock_for_stop()) {
                _guest_state = SYLE_GUEST_QUARANTINED;
                _quarantine = quarantine_stage::terminal;
                return -SYLE_GUEST_EQUARANTINED;
            }
        }
        // runtime gate 已关闭，绝不回退为可 START 恢复的 STOPPED 态。
        _vm.set_running(false);
        _guest_state = SYLE_GUEST_QUARANTINED;
        _quarantine = quarantine_stage::release_retry;
        return 0;
    }

    int64_t mgr::dispose_locked() noexcept {
        auto edit = _vm.acquire_aperture_edit();
        if (!edit)
            return -SYLE_GUEST_EBUSY;
        const int64_t q = quiesce_locked();
        if (q)
            return q;
        if (_quarantine != quarantine_stage::teardown_retry) {
            if (_backend.release(_backend_ctx) || !_vm.pt_bars_empty()) {
                _guest_state = SYLE_GUEST_QUARANTINED;
                _quarantine = quarantine_stage::release_retry;
                return -SYLE_GUEST_EQUARANTINED;
            }
            _vm.reset_after_release();
        }
        if (!_vm.try_close_devices()) {
            _guest_state = SYLE_GUEST_QUARANTINED;
            _quarantine = quarantine_stage::teardown_retry;
            return -SYLE_GUEST_EQUARANTINED;
        }
        _vm.set_running(false);
        _quarantine = quarantine_stage::none;
        _guest_state = SYLE_GUEST_EMPTY;
        _handle = 0;
        return 0;
    }

    int64_t mgr::disable_locked() noexcept {
        if (_phase == HV_INSTANCE_EMPTY ||
            (_phase == HV_INSTANCE_DISABLED && !_hv._service_registered))
            return 0;
        _phase = HV_INSTANCE_DRAINING;
        // 先停止正在运行或此前停止失败（隔离态）的 VM，再吊销直通设备以确保重试可前进。
        if (_configured && (_guest_state == SYLE_GUEST_RUNNING || _guest_state == SYLE_GUEST_QUARANTINED)) {
            const int64_t stop_rc = stop_for_drain_locked();
            if (stop_rc)
                return stop_rc;
        }
        // DMA-before-release 不变量：任何直通设备仍处于已分配或隔离态时严禁释放内存或调用 backend.release。
        if (!drain_devices_clear())
            return -SYLE_GUEST_EQUARANTINED;
        int64_t result = 0;
        if (!_configured) {
            result = -SYLE_GUEST_ENOTSUP;
        } else if (_guest_state != SYLE_GUEST_EMPTY) {
            syle::detail::busy_scope busy(_op_busy);
            result = dispose_locked();
        }
        if (!result) {
            if (_vm.has_any_cpu())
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

    int64_t mgr::disable() noexcept {
        auto edit = _vm.acquire_aperture_edit();
        if (!edit || _transitioning || _op_busy)
            return -SYLE_GUEST_EBUSY;
        if (_phase == HV_INSTANCE_EMPTY ||
            (_phase == HV_INSTANCE_DISABLED && !_hv._service_registered))
            return 0;
        syle::detail::busy_scope busy(_transitioning);
        return disable_locked();
    }

    int64_t mgr::shutdown() noexcept {
        auto edit = _vm.acquire_aperture_edit();
        if (!edit || _transitioning || _op_busy)
            return -SYLE_GUEST_EBUSY;
        syle::detail::busy_scope busy(_transitioning);
        const auto result = disable_locked();
        if (result)
            return result;
        if (_hv.shutdown_backend() != syle::hv_status::ok)
            return -SYLE_GUEST_EBUSY;
        _backend = {};
        _backend_ctx = nullptr;
        _manager = 0;
        _handle = 0;
        _guest_state = SYLE_GUEST_EMPTY;
        _quarantine = quarantine_stage::none;
        _configured = false;
        _vm.set_running(false);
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

    int64_t mgr::dispatch_call_locked(uint64_t operation, uint64_t handle, uint64_t argument) noexcept {
        if (operation < SYLE_GUEST_CREATE || operation > SYLE_GUEST_CONSOLE_SPACE)
            return -SYLE_GUEST_EINVAL;
        if (operation == SYLE_GUEST_CREATE) {
            auto edit = _vm.acquire_aperture_edit();
            if (!edit)
                return -SYLE_GUEST_EBUSY;
            if (!guest_control_create_arg_valid(handle, argument))
                return -SYLE_GUEST_EINVAL;
            if (!_configured)
                return -SYLE_GUEST_ENOTSUP;
            if (_guest_state != SYLE_GUEST_EMPTY)
                return -SYLE_GUEST_EBUSY;
            if (_generation >= _slot_policy.generation_limit ||
                _generation == static_cast<uint64_t>(INT64_MAX))
                return -SYLE_GUEST_EEXHAUSTED;
            _handle = ++_generation;
            _guest_state = SYLE_GUEST_READY;
            int prep_rc = 0;
            {
                syle::detail::busy_scope preparing(_preparing);
                prep_rc = _backend.prepare(_backend_ctx, argument);
            }
            if (prep_rc) {
                _guest_state = SYLE_GUEST_QUARANTINED;
                _quarantine = quarantine_stage::terminal;
                if (dispose_locked())
                    return -SYLE_GUEST_EQUARANTINED;
                return -SYLE_GUEST_EBACKEND;
            }
            return static_cast<int64_t>(_handle);
        }
        if (operation == SYLE_GUEST_CONSOLE_SEND ? argument > 255 : argument != 0)
            return -SYLE_GUEST_EINVAL;
        if (!_configured)
            return -SYLE_GUEST_ENOTSUP;
        if (operation == SYLE_GUEST_REAP) {
            if (handle)
                return -SYLE_GUEST_EINVAL;
            return _guest_state == SYLE_GUEST_EMPTY ? 0 : dispose_locked();
        }
        if (!handle || handle != _handle || _guest_state == SYLE_GUEST_EMPTY)
            return -SYLE_GUEST_ENOENT;
        if (operation == SYLE_GUEST_STATUS)
            return _guest_state;
        if (operation == SYLE_GUEST_DESTROY)
            return dispose_locked();
        if (_guest_state == SYLE_GUEST_QUARANTINED) {
            if (operation == SYLE_GUEST_STOP && _quarantine == quarantine_stage::stop_retry && !_vm.clock().failed())
                return stop_locked();
            return -SYLE_GUEST_EQUARANTINED;
        }
        if (operation == SYLE_GUEST_CONSOLE_SPACE) {
            if (_guest_state != SYLE_GUEST_RUNNING)
                return -SYLE_GUEST_ESTATE;
            if (!_backend.console_space)
                return -SYLE_GUEST_ENOTSUP;
            int available = _backend.console_space(_backend_ctx);
            return available > 16 ? -SYLE_GUEST_EBACKEND : available;
        }
        if (operation == SYLE_GUEST_CONSOLE_SEND)
            return _backend.console_send
                       ? _backend.console_send(_backend_ctx, static_cast<uint8_t>(argument))
                       : -SYLE_GUEST_ENOTSUP;
        if (operation == SYLE_GUEST_CONSOLE_RECV)
            return _backend.console_recv ? _backend.console_recv(_backend_ctx) : -SYLE_GUEST_ENOTSUP;
        if (operation == SYLE_GUEST_START || operation == SYLE_GUEST_STEP) {
            if (operation == SYLE_GUEST_STEP
                    ? _guest_state != SYLE_GUEST_RUNNING
                    : (_guest_state != SYLE_GUEST_READY && _guest_state != SYLE_GUEST_STOPPED &&
                       _guest_state != SYLE_GUEST_POWERED_OFF))
                return -SYLE_GUEST_ESTATE;
            if (operation == SYLE_GUEST_STEP && _vm.any_cpu_stopped())
                return -SYLE_GUEST_ESTATE;
            if (operation == SYLE_GUEST_START) {
                const auto resume_rc = _vm.resume_for_start();
                if (resume_rc == syle::vm::resume_status::busy)
                    return -SYLE_GUEST_EBUSY;
                if (resume_rc == syle::vm::resume_status::failed) {
                    _vm.set_running(false);
                    _guest_state = SYLE_GUEST_QUARANTINED;
                    _quarantine = quarantine_stage::terminal;
                    return -SYLE_GUEST_EQUARANTINED;
                }
            }
            int result;
            {
                syle::detail::busy_scope execution_callback(_backend_active);
                result = _backend.start(_backend_ctx);
            }
            if (result == SYLE_GUEST_POWERED_OFF) {
                _vm.set_running(false);
                _guest_state = SYLE_GUEST_POWERED_OFF;
                return result;
            }
            if (result) {
                _vm.set_running(false);
                _guest_state = SYLE_GUEST_QUARANTINED;
                _quarantine = quarantine_stage::terminal;
                return -SYLE_GUEST_EBACKEND;
            }
            _guest_state = SYLE_GUEST_RUNNING;
            _vm.set_running(true);
            return 0;
        }
        if (_guest_state == SYLE_GUEST_STOPPED)
            return 0;
        if (_guest_state != SYLE_GUEST_RUNNING)
            return -SYLE_GUEST_ESTATE;
        return stop_locked();
    }

    int64_t mgr::call(uint64_t owner, uint64_t operation, uint64_t handle, uint64_t argument) noexcept {
        if (!owner || owner != _manager)
            return -SYLE_GUEST_EPERM;
        const bool reconfigures = operation == SYLE_GUEST_CREATE || operation == SYLE_GUEST_DESTROY ||
                                  operation == SYLE_GUEST_REAP || operation == SYLE_GUEST_STOP;
        auto edit = _vm.acquire_aperture_edit(reconfigures);
        if (!edit || _transitioning || _op_busy)
            return -SYLE_GUEST_EBUSY;
        if (_phase == HV_INSTANCE_DRAINING && operation != SYLE_GUEST_STOP)
            return -SYLE_GUEST_EQUARANTINED;
        if (_phase != HV_INSTANCE_ENABLED &&
            !(_phase == HV_INSTANCE_DRAINING && operation == SYLE_GUEST_STOP))
            return -SYLE_GUEST_ENOTSUP;

        {
            // 在触发任何副作用前校验参数并串行执行预排空与设备回收；
            // 随后释放 _transitioning 以便 backend.prepare() 内合法调用 register_service() / attach_memory()。
            syle::detail::busy_scope pre_busy(_transitioning);

            if (operation == SYLE_GUEST_CREATE) {
                if (!guest_control_create_arg_valid(handle, argument) ||
                    (_slot_policy.boot_profile_only &&
                     (argument & SYLE_GUEST_CREATE_PROFILE_MASK) != SYLE_GUEST_BOOT_PROFILE) ||
                    (_admit_width && !_admit_width(_backend_ctx, argument >> SYLE_GUEST_CREATE_VCPU_SHIFT)))
                    return -SYLE_GUEST_EINVAL;
                if (_generation >= _slot_policy.generation_limit)
                    return -SYLE_GUEST_EEXHAUSTED;
                if (!_configured)
                    return -SYLE_GUEST_ENOTSUP;
                if (_guest_state != SYLE_GUEST_EMPTY)
                    return -SYLE_GUEST_EBUSY;
                if (_generation == static_cast<uint64_t>(INT64_MAX))
                    return -SYLE_GUEST_EEXHAUSTED;
                if (!drain_devices_clear())
                    return -SYLE_GUEST_EQUARANTINED;
            } else if (operation == SYLE_GUEST_REAP) {
                if (handle || argument)
                    return -SYLE_GUEST_EINVAL;
                if (!_configured)
                    return -SYLE_GUEST_ENOTSUP;
                if (_guest_state == SYLE_GUEST_RUNNING || _guest_state == SYLE_GUEST_QUARANTINED) {
                    const int64_t stop_rc = stop_for_drain_locked();
                    if (stop_rc)
                        return stop_rc;
                }
                if (!drain_devices_clear())
                    return -SYLE_GUEST_EQUARANTINED;
            } else if (operation == SYLE_GUEST_DESTROY) {
                if (argument)
                    return -SYLE_GUEST_EINVAL;
                if (!_configured)
                    return -SYLE_GUEST_ENOTSUP;
                if (!handle || handle != _handle || _guest_state == SYLE_GUEST_EMPTY)
                    return -SYLE_GUEST_ENOENT;
                if (_guest_state == SYLE_GUEST_RUNNING || _guest_state == SYLE_GUEST_QUARANTINED) {
                    const int64_t stop_rc = stop_for_drain_locked();
                    if (stop_rc)
                        return stop_rc;
                }
                if (!drain_devices_clear())
                    return -SYLE_GUEST_EQUARANTINED;
            }
        }

        syle::detail::busy_scope op_busy(_op_busy);
        return dispatch_call_locked(operation, handle, argument);
    }

    int64_t mgr::exit_manager() noexcept {
        if (_manager_closed)
            return -SYLE_GUEST_EPERM;
        int64_t result = shutdown();
        if (!result)
            _manager_closed = true;
        return result;
    }

    bool mgr::powered_off() const noexcept {
        return _phase == HV_INSTANCE_ENABLED && _guest_state == SYLE_GUEST_POWERED_OFF;
    }

    bool mgr::register_service(const hv_instance_service *service, void *context,
                               const void **hv_identity) noexcept {
        if (!hv_identity || _manager_closed || _transitioning ||
            (_phase != HV_INSTANCE_ENABLED && _phase != HV_INSTANCE_DISABLED))
            return false;
        if (!_hv.register_service(service, context))
            return false;
        *hv_identity = &_hv;
        return true;
    }

    mgr &management() noexcept {
        if (!management_instance) {
            management_instance = ::new (management_storage) mgr(1, kSlotPolicies[0]);
        }
        return *management_instance;
    }

    namespace {
        struct round_step {
            mgr *machine{};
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

        // 仅 BSP 准入管理命令；工作核可在不同槽位执行 round_step::run，但不得递归准入命令。
        struct management_group {
            enum class phase : uint8_t { disabled, enabled, draining, closing } state{};
            bool busy{};
            unsigned registered{};
            mgr *preparing{};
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

            // 执行器失败可能遗留在途工作核，需等待下一次 guard 确认排空后再检查回执。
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
    }  // namespace

    static mgr *register_extra(unsigned index, const guest_backend &backend, void *context,
                               const hv_instance_resources &resources, void *resource_context,
                               width_admission admit) noexcept {
        management_guard guard;
        if (!guard.ready || index == 0 || index >= capacity || group.registered != index || group.execute ||
            group.legacy || group.state != management_group::phase::disabled)
            return nullptr;
        auto &slot = slots[index];
        if (!slot)
            slot = ::new (extra_storage[index - 1]) mgr(1, kSlotPolicies[index]);
        if (!slot->initialize(1, &backend, context, &resources, resource_context, admit))
            return nullptr;
        ++group.registered;
        return slot;
    }

    mgr *register_secondary(const guest_backend &backend, void *context,
                            const hv_instance_resources &resources, void *resource_context,
                            width_admission admit) noexcept {
        return register_extra(1, backend, context, resources, resource_context, admit);
    }

    mgr *register_tertiary(const guest_backend &backend, void *context,
                           const hv_instance_resources &resources, void *resource_context,
                           width_admission admit) noexcept {
        return register_extra(2, backend, context, resources, resource_context, admit);
    }

    static bool install_executor(pool_executor pool, round_executor legacy, void *context,
                                 bool (*drain)(void *) noexcept) noexcept {
        management_guard guard;
        if (!guard.ready || !group.registered || group.execute || group.legacy ||
            group.state == management_group::phase::draining || group.state == management_group::phase::closing)
            return false;
        if (legacy && group.registered != 2)
            return false;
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
        if (!guard.ready || group.state != management_group::phase::disabled || group.registered)
            return false;
        if (!management().initialize(1, backend, context, resources, resource_context, admit))
            return false;
        slots[0] = management_instance;
        group.registered = 1;
        return true;
    }

    mgr *register_machine(const guest_backend &backend, void *context,
                          const hv_instance_resources &resources, void *resource_context,
                          width_admission admit) noexcept {
        return register_primary(&backend, context, &resources, resource_context, admit) ? &management() : nullptr;
    }

}  // namespace vmm

extern "C" bool hv_management_register(const guest_backend *backend, void *context,
                                       const hv_instance_resources *resources, void *resource_context) {
    return vmm::register_primary(backend, context, resources, resource_context);
}

extern "C" bool hv_management_bind(const guest_backend *backend, void *context) {
    return hv_management_register(backend, context, nullptr, nullptr) && hv_enable() == 0;
}

extern "C" bool hv_management_register_service(const hv_instance_service *service, void *context,
                                               const void **hv_identity) {
    if (vmm::group.preparing)
        return vmm::group.preparing->register_service(service, context, hv_identity);
    vmm::management_guard guard;
    if (!guard.ready || vmm::group.state == vmm::management_group::phase::draining ||
        vmm::group.state == vmm::management_group::phase::closing)
        return false;
    return vmm::management().register_service(service, context, hv_identity);
}

extern "C" int64_t hv_enable(void) {
    vmm::management_guard guard;
    return guard.ready ? vmm::group.enable() : -SYLE_GUEST_EBUSY;
}

extern "C" int64_t hv_disable(void) {
    vmm::management_guard guard;
    return guard.ready ? vmm::group.disable() : -SYLE_GUEST_EBUSY;
}

extern "C" int64_t hv_management_call(uint64_t operation, uint64_t handle, uint64_t argument) {
    vmm::management_guard guard;
    return guard.ready ? vmm::group.call(operation, handle, argument) : -SYLE_GUEST_EBUSY;
}

extern "C" int64_t hv_management_exit(void) {
    vmm::management_guard guard;
    return guard.ready ? vmm::group.exit() : -SYLE_GUEST_EBUSY;
}

extern "C" bool hv_management_powered_off(void) {
    vmm::management_guard guard;
    if (!guard.ready || vmm::group.state != vmm::management_group::phase::enabled)
        return false;
    return vmm::management().powered_off();
}
