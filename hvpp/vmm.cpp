#include <cstddef>
#include <new>

#include "vmm.hpp"
#include "support/busy_scope.hpp"

namespace vmm {

    namespace {
        alignas(mgr) constinit std::byte management_storage[sizeof(mgr)]{};
        constinit mgr *management_instance{};
    }  // namespace

    mgr::slot::slot(mgr *owner, uint64_t bootstrap_manager, slot_policy policy, uint64_t vm_id) noexcept
        : _owner(owner), _vm_id(vm_id), _slot_policy(policy), _manager(bootstrap_manager) {}

    mgr::slot::~slot() noexcept {
        if (_phase != HV_INSTANCE_EMPTY || _transitioning || _draining_devices || _op_busy ||
            _resources_owned || _service_registered || _guest_state != SYLE_GUEST_EMPTY)
            __builtin_trap();
    }

    int64_t mgr::slot::acquire_resources() noexcept {
        if (!_resources.acquire)
            return 0;
        /* A callback can acquire partially before reporting failure. Ownership is
         * recorded first and remains set until an explicit release succeeds. */
        _resources_owned = true;
        return _resources.acquire(_resource_context) ? -SYLE_GUEST_EQUARANTINED : 0;
    }

    int64_t mgr::slot::release_resources() noexcept {
        if (_service_registered && _service.drain(_service_context))
            return -SYLE_GUEST_EQUARANTINED;
        if (_resources_owned) {
            if (_resources.release(_resource_context))
                return -SYLE_GUEST_EQUARANTINED;
            _resources_owned = false;
        }
        return 0;
    }

    bool mgr::slot::accepts_service(const hv_instance_service *service, void *context) const noexcept {
        return service && service->drain &&
               (!_service_registered || (_service.drain == service->drain && _service_context == context));
    }

    bool mgr::slot::register_service_locked(const hv_instance_service *service, void *context) noexcept {
        if (!accepts_service(service, context))
            return false;
        if (_service_registered)
            return true;
        _service = *service;
        _service_context = context;
        _service_registered = true;
        return true;
    }

    void mgr::slot::reset_resources() noexcept {
        _resources = {};
        _resource_context = nullptr;
        _service = {};
        _service_context = nullptr;
        _service_registered = false;
    }

    bool mgr::slot::drain_devices_clear() noexcept {
        if (!_owner || !_vm_id)
            return false;
        auto &admit = _owner->_admit;
        if (admit.has_retained(_vm_id)) {
            syle::detail::busy_scope drain_busy(_draining_devices);
            (void)admit.reap(_vm_id);
        }
        return admit.assigned_count(_vm_id) == 0 && !admit.has_retained(_vm_id);
    }

    bool mgr::slot::drain_memory_clear() noexcept {
        if (!_owner || !_vm_id)
            return false;
        auto &quota = _owner->_quota;
        if (quota.has_retained(_vm_id))
            (void)quota.reap(_vm_id);
        return quota.active_count(_vm_id) == 0 && !quota.has_retained(_vm_id);
    }

    bool mgr::slot::initialize(uint64_t owner, const guest_backend *backend, void *context,
                               const hv_instance_resources *resources, void *resource_context,
                               width_admission admit) noexcept {
        if (_manager_closed || _phase != HV_INSTANCE_EMPTY || _transitioning || _op_busy ||
            _resources_owned || _service_registered || !owner || !backend || !backend->prepare ||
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
        _resources = resources ? *resources : hv_instance_resources{};
        _resource_context = resource_context;
        _phase = HV_INSTANCE_DISABLED;
        return true;
    }

    int64_t mgr::slot::enable() noexcept {
        if (_transitioning || _op_busy)
            return -SYLE_GUEST_EBUSY;
        if (_phase == HV_INSTANCE_DRAINING)
            return -SYLE_GUEST_EQUARANTINED;
        if (_phase == HV_INSTANCE_EMPTY)
            return -SYLE_GUEST_ENOTSUP;
        if (_phase == HV_INSTANCE_ENABLED)
            return 0;
        if (_resources.acquire) {
            int64_t result;
            {
                syle::detail::busy_scope busy(_transitioning);
                result = acquire_resources();
            }
            if (result) {
                _phase = HV_INSTANCE_DRAINING;
                return result;
            }
        }
        _phase = HV_INSTANCE_ENABLED;
        return 0;
    }

    int64_t mgr::slot::stop_locked(bool for_drain) noexcept {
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

    int64_t mgr::slot::stop_for_drain_locked() noexcept {
        if (_op_busy)
            return -SYLE_GUEST_EBUSY;
        syle::detail::busy_scope busy(_op_busy);
        if (!_configured || _guest_state == SYLE_GUEST_EMPTY)
            return 0;
        if (_guest_state == SYLE_GUEST_RUNNING || _guest_state == SYLE_GUEST_QUARANTINED)
            return stop_locked(true);
        return 0;
    }

    int64_t mgr::slot::quiesce_locked() noexcept {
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

    int64_t mgr::slot::dispose_locked() noexcept {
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

    int64_t mgr::slot::disable_locked() noexcept {
        if (_phase == HV_INSTANCE_EMPTY ||
            (_phase == HV_INSTANCE_DISABLED && !_service_registered))
            return 0;
        _phase = HV_INSTANCE_DRAINING;
        // 先停止正在运行或此前停止失败（隔离态）的 VM，再吊销直通设备以确保重试可前进。
        if (_configured && (_guest_state == SYLE_GUEST_RUNNING || _guest_state == SYLE_GUEST_QUARANTINED)) {
            const int64_t stop_rc = stop_for_drain_locked();
            if (stop_rc)
                return stop_rc;
        }
        // DMA-before-release 不变量：本槽位任意直通设备仍处于已分配或隔离态时严禁释放内存或调用 backend.release。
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
            result = release_resources();
        if (!result)
            _phase = HV_INSTANCE_DISABLED;
        return result;
    }

    int64_t mgr::slot::disable() noexcept {
        auto edit = _vm.acquire_aperture_edit();
        if (!edit || _transitioning || _op_busy)
            return -SYLE_GUEST_EBUSY;
        if (_phase == HV_INSTANCE_EMPTY ||
            (_phase == HV_INSTANCE_DISABLED && !_service_registered))
            return 0;
        syle::detail::busy_scope busy(_transitioning);
        return disable_locked();
    }

    int64_t mgr::slot::shutdown() noexcept {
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
        reset_resources();
        _phase = HV_INSTANCE_EMPTY;
        return 0;
    }

    int64_t mgr::slot::dispatch_call_locked(uint64_t operation, uint64_t handle, uint64_t argument) noexcept {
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

    int64_t mgr::slot::call(uint64_t owner, uint64_t operation, uint64_t handle, uint64_t argument) noexcept {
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

    int64_t mgr::slot::exit_manager() noexcept {
        if (_manager_closed)
            return -SYLE_GUEST_EPERM;
        int64_t result = shutdown();
        if (!result)
            _manager_closed = true;
        return result;
    }

    bool mgr::slot::powered_off() const noexcept {
        return _phase == HV_INSTANCE_ENABLED && _guest_state == SYLE_GUEST_POWERED_OFF;
    }

    bool mgr::slot::register_service(const hv_instance_service *service, void *context,
                                     const void **hv_identity) noexcept {
        if (!hv_identity || _manager_closed || _transitioning ||
            (_phase != HV_INSTANCE_ENABLED && _phase != HV_INSTANCE_DISABLED))
            return false;
        if (!register_service_locked(service, context))
            return false;
        *hv_identity = &_hv;
        return true;
    }

    mgr::mgr(uint64_t bootstrap_manager, slot_policy primary_policy) noexcept
        : _slots{
              slot(this, bootstrap_manager, primary_policy, 1u),
              slot(this, bootstrap_manager, kDefaultSlotPolicies[1], 2u),
              slot(this, bootstrap_manager, kDefaultSlotPolicies[2], 3u),
          } {}

    mgr::~mgr() noexcept {
        if (_group_busy || _prepare_lock || _preparing_slot != nullptr || _quota.active_count(0) != 0u ||
            _quota.has_retained(0) || _admit.assigned_count(0) != 0u || _admit.has_retained(0))
            __builtin_trap();
        for (unsigned i = 0; i < kMaxSlots; ++i) {
            if (_slots[i].phase() != HV_INSTANCE_EMPTY || _slots[i].state() != SYLE_GUEST_EMPTY)
                __builtin_trap();
        }
    }

    bool mgr::round_step::run(void *context) noexcept {
        auto &step = *static_cast<round_step *>(context);
        if (__atomic_exchange_n(&step.claimed, true, __ATOMIC_ACQ_REL)) {
            __atomic_store_n(&step.duplicate, true, __ATOMIC_RELEASE);
            return false;
        }
        step.result = step.machine->call(1, step.operation, step.handle, 0);
        return step.result >= 0;
    }

    bool mgr::group_closed() const noexcept {
        for (unsigned i = 0; i < kMaxSlots; ++i)
            if (_slots[i]._manager_closed)
                return true;
        return false;
    }

    bool mgr::group_draining() const noexcept {
        for (unsigned i = 0; i < _registered; ++i)
            if (_slots[i]._phase == HV_INSTANCE_DRAINING)
                return true;
        return false;
    }

    bool mgr::group_enabled() const noexcept {
        if (!_registered || group_closed())
            return false;
        for (unsigned i = 0; i < _registered; ++i)
            if (_slots[i]._phase != HV_INSTANCE_ENABLED)
                return false;
        return true;
    }

    bool mgr::group_all_disabled() const noexcept {
        if (group_closed())
            return false;
        for (unsigned i = 0; i < _registered; ++i)
            if (_slots[i]._phase != HV_INSTANCE_DISABLED)
                return false;
        return true;
    }

    mgr::slot *mgr::register_slot(unsigned index, const guest_backend *backend, void *context,
                                  const hv_instance_resources *resources, void *resource_context,
                                  width_admission admit) noexcept {
        group_guard guard(*this);
        if (!guard.ready || index >= kMaxSlots || _registered != index || !group_all_disabled())
            return nullptr;
        if (index > 0 && (_execute || _legacy))
            return nullptr;
        auto &s = _slots[index];
        if (!s.initialize(1, backend, context, resources, resource_context, admit))
            return nullptr;
        ++_registered;
        return &s;
    }

    bool mgr::install_executor(pool_executor pool, round_executor legacy, void *context,
                               bool (*drain)(void *) noexcept) noexcept {
        group_guard guard(*this);
        if (!guard.ready || !_registered || _execute || _legacy || group_draining() || group_closed())
            return false;
        if (legacy && _registered != 2)
            return false;
        _execute = pool;
        _legacy = legacy;
        _exec_context = context;
        _exec_drain = drain;
        return true;
    }

    bool mgr::install_pool_executor(pool_executor execute, void *context, bool (*drain)(void *) noexcept) noexcept {
        return execute && drain && install_executor(execute, nullptr, context, drain);
    }

    bool mgr::install_round_executor(round_executor execute, void *context, bool (*drain)(void *) noexcept) noexcept {
        return execute && install_executor(nullptr, execute, context, drain);
    }

    int64_t mgr::group_disable_locked() noexcept {
        for (unsigned i = _registered; i; --i) {
            const auto rc = _slots[i - 1].disable();
            if (rc)
                return rc;
        }
        return 0;
    }

    int64_t mgr::group_enable_locked() noexcept {
        if (group_closed())
            return -SYLE_GUEST_EPERM;
        if (group_draining())
            return -SYLE_GUEST_EQUARANTINED;
        if (group_enabled())
            return 0;
        if (!_registered)
            return -SYLE_GUEST_ENOTSUP;
        for (unsigned i = 0; i < _registered; ++i) {
            const auto rc = _slots[i].enable();
            if (!rc)
                continue;
            const auto rollback = group_disable_locked();
            return rollback ? rollback : rc;
        }
        return 0;
    }

    int64_t mgr::group_exit_locked() noexcept {
        while (_registered > 1) {
            const auto rc = _slots[_registered - 1].exit_manager();
            if (rc)
                return rc;
            --_registered;
        }
        _execute = nullptr;
        _legacy = nullptr;
        _exec_drain = nullptr;
        _exec_context = nullptr;
        return _slots[0].exit_manager();
    }

    // 执行器失败可能遗留在途工作核，需等待下一次 guard 确认排空后再检查回执。
    int64_t mgr::group_dispatch_locked(unsigned mask) noexcept {
        if (_execute) {
            for (unsigned i = 0; i < kMaxSlots; ++i)
                _arguments[i] = (mask & (1u << i)) ? &_steps[i] : nullptr;
            if (!_execute(_exec_context, mask, round_step::run, _arguments))
                return -SYLE_GUEST_EBACKEND;
        } else if (_legacy && mask == 2) {
            if (!_legacy(_exec_context, true, round_step::run, nullptr, &_steps[1]))
                return -SYLE_GUEST_EBACKEND;
        } else if (mask == 3 && _registered == 2) {
            const bool first = _secondary_first;
            _secondary_first = !first;
            if (_legacy) {
                if (!_legacy(_exec_context, first, round_step::run, &_steps[0], &_steps[1]))
                    return -SYLE_GUEST_EBACKEND;
            } else {
                round_step::run(&_steps[first]);
                round_step::run(&_steps[!first]);
            }
        } else {
            return -SYLE_GUEST_ENOTSUP;
        }
        int64_t result = 0;
        for (unsigned i = 0; i < kMaxSlots; ++i) {
            if (!(mask & (1u << i)))
                continue;
            const auto &step = _steps[i];
            if (!step.claimed || step.duplicate)
                return -SYLE_GUEST_EBACKEND;
            if (step.result < 0)
                return step.result;
            if (step.result)
                result = SYLE_GUEST_POWERED_OFF;
        }
        return result;
    }

    int64_t mgr::group_round_pool_locked(uint64_t handle, uint64_t mask) noexcept {
        if (handle || !mask || mask >= (1u << kMaxSlots))
            return -SYLE_GUEST_EINVAL;
        if (!_execute)
            return -SYLE_GUEST_ENOTSUP;
        unsigned running = 0;
        for (unsigned i = 0; i < _registered; ++i) {
            const auto current = _slots[i].running_handle();
            if (!current)
                continue;
            running |= 1u << i;
            _steps[i] = {&_slots[i], current, SYLE_GUEST_STEP};
        }
        if (mask != running)
            return -SYLE_GUEST_ESTATE;
        return group_dispatch_locked(running);
    }

    int64_t mgr::group_round_locked(uint64_t primary, uint64_t secondary) noexcept {
        if (!primary || primary >= kSecondaryBase || secondary <= kSecondaryBase || secondary >= kTertiaryBase)
            return -SYLE_GUEST_EINVAL;
        if (_registered < 2)
            return -SYLE_GUEST_ENOTSUP;
        const auto a = _slots[0].call(1, SYLE_GUEST_STATUS, primary, 0);
        if (a < 0)
            return a;
        const auto b = _slots[1].call(1, SYLE_GUEST_STATUS, secondary, 0);
        if (b < 0)
            return b;
        if (a != SYLE_GUEST_RUNNING || b != SYLE_GUEST_RUNNING)
            return -SYLE_GUEST_ESTATE;
        _steps[0] = {&_slots[0], primary, SYLE_GUEST_STEP};
        _steps[1] = {&_slots[1], secondary, SYLE_GUEST_STEP};
        return group_dispatch_locked(3);
    }

    int64_t mgr::group_call_locked(uint64_t op, uint64_t handle, uint64_t argument) noexcept {
        if (group_closed())
            return -SYLE_GUEST_EPERM;
        if (group_draining() && op != SYLE_GUEST_STOP)
            return -SYLE_GUEST_EQUARANTINED;
        if (op == SYLE_GUEST_ROUND)
            return group_round_locked(handle, argument);
        unsigned index = 0;
        if (op == SYLE_GUEST_ROUND_POOL)
            return group_round_pool_locked(handle, argument);
        if (op == SYLE_GUEST_CREATE_SLOT || op == SYLE_GUEST_REAP_SLOT) {
            if (handle >= kMaxSlots || (op == SYLE_GUEST_REAP_SLOT && argument))
                return -SYLE_GUEST_EINVAL;
            index = static_cast<unsigned>(handle);
            handle = 0;
            op = op == SYLE_GUEST_CREATE_SLOT ? SYLE_GUEST_CREATE : SYLE_GUEST_REAP;
        } else if (op == SYLE_GUEST_CREATE_SECONDARY || op == SYLE_GUEST_REAP_SECONDARY ||
                   op == SYLE_GUEST_CREATE_TERTIARY || op == SYLE_GUEST_REAP_TERTIARY) {
            const bool create = op == SYLE_GUEST_CREATE_SECONDARY || op == SYLE_GUEST_CREATE_TERTIARY;
            if (handle || (!create && argument))
                return -SYLE_GUEST_EINVAL;
            index = op == SYLE_GUEST_CREATE_SECONDARY || op == SYLE_GUEST_REAP_SECONDARY ? 1 : 2;
            op = create ? SYLE_GUEST_CREATE : SYLE_GUEST_REAP;
        } else if (op != SYLE_GUEST_CREATE && op != SYLE_GUEST_REAP) {
            if (handle >= kSecondaryBase)
                index = 1;
            if (handle >= kTertiaryBase)
                index = 2;
        }
        if (index && index >= _registered)
            return -SYLE_GUEST_ENOTSUP;
        auto &machine = _slots[index];
        if (op == SYLE_GUEST_START || op == SYLE_GUEST_STEP) {
            if (!_execute && _registered <= 2 && (!_legacy || !index))
                return machine.call(1, op, handle, argument);
            if (argument)
                return -SYLE_GUEST_EINVAL;
            const auto status = machine.call(1, SYLE_GUEST_STATUS, handle, 0);
            if (status < 0)
                return status;
            if (status == SYLE_GUEST_QUARANTINED)
                return -SYLE_GUEST_EQUARANTINED;
            if ((op == SYLE_GUEST_STEP) != (status == SYLE_GUEST_RUNNING))
                return -SYLE_GUEST_ESTATE;
            _steps[index] = {&machine, handle, op};
            return group_dispatch_locked(1u << index);
        }
        struct prepare_lock_guard {
            bool &lock;

            explicit prepare_lock_guard(bool &l) noexcept : lock(l) {
                while (__atomic_exchange_n(&lock, true, __ATOMIC_ACQ_REL)) {
                    while (__atomic_load_n(&lock, __ATOMIC_RELAXED))
                        __asm__ volatile("pause" ::: "memory");
                }
            }

            ~prepare_lock_guard() noexcept {
                __atomic_store_n(&lock, false, __ATOMIC_RELEASE);
            }

            prepare_lock_guard(const prepare_lock_guard &) = delete;
            prepare_lock_guard &operator=(const prepare_lock_guard &) = delete;
        };

        struct prepare_slot_scope {
            mgr &owner;
            bool active{};

            prepare_slot_scope(mgr &m, mgr::slot *target) noexcept : owner(m), active(target != nullptr) {
                if (active) {
                    prepare_lock_guard lock(owner._prepare_lock);
                    owner._preparing_slot = target;
                }
            }

            ~prepare_slot_scope() noexcept {
                if (active) {
                    prepare_lock_guard lock(owner._prepare_lock);
                    owner._preparing_slot = nullptr;
                }
            }

            prepare_slot_scope(const prepare_slot_scope &) = delete;
            prepare_slot_scope &operator=(const prepare_slot_scope &) = delete;
        };

        prepare_slot_scope preparing(*this, op == SYLE_GUEST_CREATE ? &machine : nullptr);
        return machine.call(1, op, handle, argument);
    }

    int64_t mgr::group_enable() noexcept {
        group_guard guard(*this);
        return guard.ready ? group_enable_locked() : -SYLE_GUEST_EBUSY;
    }

    int64_t mgr::group_disable() noexcept {
        group_guard guard(*this);
        return guard.ready ? group_disable_locked() : -SYLE_GUEST_EBUSY;
    }

    int64_t mgr::group_call(uint64_t op, uint64_t handle, uint64_t argument) noexcept {
        group_guard guard(*this);
        return guard.ready ? group_call_locked(op, handle, argument) : -SYLE_GUEST_EBUSY;
    }

    int64_t mgr::group_exit() noexcept {
        group_guard guard(*this);
        return guard.ready ? group_exit_locked() : -SYLE_GUEST_EBUSY;
    }

    bool mgr::group_powered_off() noexcept {
        group_guard guard(*this);
        if (!guard.ready || !group_enabled())
            return false;
        return _slots[0].powered_off();
    }

    bool mgr::group_register_service(const hv_instance_service *service, void *context,
                                     const void **hv_identity) noexcept {
        group_guard guard(*this);
        if (guard.acquired) {
            if (!guard.ready || group_draining() || group_closed())
                return false;
            return _slots[0].register_service(service, context, hv_identity);
        }
        // 仅允许在 SYLE_GUEST_CREATE 的 prepare 重入窗口内经受保护令牌注册服务，
        // 严禁在获取 group_guard 前无锁读取 _preparing_slot。
        while (__atomic_exchange_n(&_prepare_lock, true, __ATOMIC_ACQ_REL)) {
            while (__atomic_load_n(&_prepare_lock, __ATOMIC_RELAXED))
                __asm__ volatile("pause" ::: "memory");
        }
        slot *target = _preparing_slot;
        const bool ok = target && __atomic_load_n(&target->_preparing, __ATOMIC_ACQUIRE) &&
                        target->register_service(service, context, hv_identity);
        __atomic_store_n(&_prepare_lock, false, __ATOMIC_RELEASE);
        return ok;
    }

    mgr &management() noexcept {
        if (!management_instance)
            management_instance = ::new (management_storage) mgr(1, mgr::kDefaultSlotPolicies[0]);
        return *management_instance;
    }

    mgr::slot *register_machine(const guest_backend &backend, void *context, const hv_instance_resources &resources,
                                void *resource_context, width_admission admit) noexcept {
        return management().register_slot(0, &backend, context, &resources, resource_context, admit);
    }

    mgr::slot *register_secondary(const guest_backend &backend, void *context, const hv_instance_resources &resources,
                                  void *resource_context, width_admission admit) noexcept {
        return management().register_slot(1, &backend, context, &resources, resource_context, admit);
    }

    mgr::slot *register_tertiary(const guest_backend &backend, void *context, const hv_instance_resources &resources,
                                 void *resource_context, width_admission admit) noexcept {
        return management().register_slot(2, &backend, context, &resources, resource_context, admit);
    }

    bool register_pool_executor(pool_executor execute, void *context, bool (*drain)(void *) noexcept) noexcept {
        return management().install_pool_executor(execute, context, drain);
    }

    bool register_round_executor(round_executor execute, void *context, bool (*drain)(void *) noexcept) noexcept {
        return management().install_round_executor(execute, context, drain);
    }

}  // namespace vmm

extern "C" bool guest_control_create_arg_valid(uint64_t handle, uint64_t argument) {
    if ((argument >> SYLE_GUEST_CREATE_VCPU_SHIFT) > SYLE_GUEST_MAX_VCPUS)
        return false;
    const uint64_t profile = argument & SYLE_GUEST_CREATE_PROFILE_MASK;
    bool valid_profile = profile == SYLE_GUEST_BOOT_PROFILE;
#ifdef SYLE_NESTED_VMX
    valid_profile |= profile == SYLE_GUEST_NESTED_BOOT_PROFILE;
#endif
    return !handle && valid_profile;
}

extern "C" bool hv_management_register(const guest_backend *backend, void *context,
                                       const hv_instance_resources *resources, void *resource_context) {
    return vmm::management().register_slot(0, backend, context, resources, resource_context) != nullptr;
}

extern "C" bool hv_management_bind(const guest_backend *backend, void *context) {
    return hv_management_register(backend, context, nullptr, nullptr) && hv_enable() == 0;
}

extern "C" bool hv_management_register_service(const hv_instance_service *service, void *context,
                                               const void **hv_identity) {
    return vmm::management().group_register_service(service, context, hv_identity);
}

extern "C" int64_t hv_enable(void) {
    return vmm::management().group_enable();
}

extern "C" int64_t hv_disable(void) {
    return vmm::management().group_disable();
}

extern "C" int64_t hv_management_call(uint64_t operation, uint64_t handle, uint64_t argument) {
    return vmm::management().group_call(operation, handle, argument);
}

extern "C" int64_t hv_management_exit(void) {
    return vmm::management().group_exit();
}

extern "C" bool hv_management_powered_off(void) {
    return vmm::management().group_powered_off();
}
