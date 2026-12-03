#include "vm.hpp"

#include <limits.h>

#include "../support/busy_scope.hpp"

namespace syle {

    vm::~vm() noexcept {
        if (_state.busy || _state.state != SYLE_GUEST_EMPTY || _owned_devices)
            __builtin_trap();
    }

    bool vm::sample_c_clock(void *raw, uint64_t &out_ns, uint64_t &out_epoch) noexcept {
        const auto *a = static_cast<const c_clock_adapter *>(raw);
        if (!a || !a->sample_ns)
            return false;
        uint64_t v = 0;
        if (!a->sample_ns(a->ctx, &v))
            return false;
        out_ns = v;
        out_epoch = 1;
        return true;
    }

    bool vm::bind_c_clock(void *ctx, bool (*sample_ns)(void *, uint64_t *)) noexcept {
        if (!sample_ns)
            return false;
        if (_clock.started()) {
            uint64_t now = 0;
            return _clock_adapter.ctx == ctx && _clock_adapter.sample_ns == sample_ns && _clock.now_ns(now);
        }
        _clock_adapter = {ctx, sample_ns};
        return _clock.bind(sample_c_clock, &_clock_adapter) && _clock.start();
    }

    void vm::teardown_owned_devices() noexcept {
        if (_owned_devices && _teardown_devices)
            _teardown_devices(_owned_devices);
        _owned_devices = nullptr;
        _teardown_devices = nullptr;
        _devices = nullptr;
        _irq_sink = {};
    }

    bool vm::emplace_devices(const syle_vm_device_bindings &devs, const syle_vm_irq_sink *sink,
                             vm_devices::vdev *(*factory)(void *storage, size_t cap, const syle_vm_device_bindings &,
                                                          const syle_vm_irq_sink *) noexcept,
                             void (*teardown)(vm_devices::vdev *) noexcept) noexcept {
        if (_devices != nullptr || !factory || !teardown)
            return false;
        _irq_sink = sink ? *sink : syle_vm_irq_sink{};
        auto *dev = factory(_device_storage, sizeof(_device_storage), devs, sink ? &_irq_sink : nullptr);
        if (!dev) {
            _irq_sink = {};
            return false;
        }
        _owned_devices = dev;
        _teardown_devices = teardown;
        _devices = dev;
        return true;
    }

    void vm::unbind_devices() noexcept {
        teardown_owned_devices();
    }

    void vm::initialize(uint64_t manager, const guest_backend *backend, void *context) noexcept {
        _run_ops = {};
        _run_budget = 0;
        _state = {};
        _state.manager = manager;
        _state.context = context;
        if (backend && backend->prepare && backend->start && backend->stop && backend->release && manager) {
            _state.backend = *backend;
            _state.configured = true;
        }
    }

    int64_t vm::dispose() noexcept {
        if (_state.state == SYLE_GUEST_RUNNING || _state.state == SYLE_GUEST_QUARANTINED) {
            if (_state.backend.stop(_state.context)) {
                _state.state = SYLE_GUEST_QUARANTINED;
                return -SYLE_GUEST_EQUARANTINED;
            }
            // A failed clock cannot resume, but must not permanently prevent
            // resource cleanup on a subsequent dispose retry.
            if (_clock.started() && !_clock.paused() && !_clock.failed() && !_clock.pause()) {
                _state.state = SYLE_GUEST_QUARANTINED;
                return -SYLE_GUEST_EQUARANTINED;
            }
            _state.state = SYLE_GUEST_STOPPED;
        }
        if (_state.backend.release(_state.context)) {
            _state.state = SYLE_GUEST_QUARANTINED;
            return -SYLE_GUEST_EQUARANTINED;
        }
        _scheduler.reset();
        _dispatcher.reset();
        _step_tx.reset();
        _clock.reset();
        _clock_adapter = {};
        teardown_owned_devices();
        _state.state = SYLE_GUEST_EMPTY;
        _state.handle = 0;
        return 0;
    }

    int64_t vm::call_locked(uint64_t operation, uint64_t handle, uint64_t argument) noexcept {
        if (operation < SYLE_GUEST_CREATE || operation > SYLE_GUEST_CONSOLE_SPACE)
            return -SYLE_GUEST_EINVAL;
        if (operation == SYLE_GUEST_CREATE) {
            uint64_t profile = argument;
#ifdef SYLE_M2_RUNTIME_SMP
                if ((argument >> SYLE_GUEST_CREATE_VCPU_SHIFT) > SYLE_GUEST_MAX_VCPUS)
                    return -SYLE_GUEST_EINVAL;
                profile = argument & SYLE_GUEST_CREATE_PROFILE_MASK;
#endif

            bool valid_profile = profile == SYLE_GUEST_BOOT_PROFILE;
#ifdef SYLE_M2_NESTED
                valid_profile |= profile == SYLE_GUEST_NESTED_BOOT_PROFILE;
#endif

            if (handle || !valid_profile)
                return -SYLE_GUEST_EINVAL;
            if (!_state.configured)
                return -SYLE_GUEST_ENOTSUP;
            if (_state.state != SYLE_GUEST_EMPTY)
                return -SYLE_GUEST_EBUSY;
            if (_state.generation == INT64_MAX)
                return -SYLE_GUEST_EEXHAUSTED;
            _state.handle = ++_state.generation;
            _state.state = SYLE_GUEST_READY;
            if (_state.backend.prepare(_state.context, argument)) {
                _state.state = SYLE_GUEST_QUARANTINED;
                if (dispose())
                    return -SYLE_GUEST_EQUARANTINED;
                return -SYLE_GUEST_EBACKEND;
            }
            return static_cast<int64_t>(_state.handle);
        }
        if (operation == SYLE_GUEST_CONSOLE_SEND ? argument > 255 : argument != 0)
            return -SYLE_GUEST_EINVAL;
        if (!_state.configured)
            return -SYLE_GUEST_ENOTSUP;
        if (operation == SYLE_GUEST_REAP) {
            if (handle)
                return -SYLE_GUEST_EINVAL;
            return _state.state == SYLE_GUEST_EMPTY ? 0 : dispose();
        }
        if (!handle || handle != _state.handle || _state.state == SYLE_GUEST_EMPTY)
            return -SYLE_GUEST_ENOENT;
        if (operation == SYLE_GUEST_STATUS)
            return _state.state;
        if (operation == SYLE_GUEST_DESTROY)
            return dispose();
        if (_state.state == SYLE_GUEST_QUARANTINED)
            return -SYLE_GUEST_EQUARANTINED;
        if (operation == SYLE_GUEST_CONSOLE_SPACE) {
            if (_state.state != SYLE_GUEST_RUNNING)
                return -SYLE_GUEST_ESTATE;
            if (!_state.backend.console_space)
                return -SYLE_GUEST_ENOTSUP;
            int available = _state.backend.console_space(_state.context);
            return available > 16 ? -SYLE_GUEST_EBACKEND : available;
        }
        if (operation == SYLE_GUEST_CONSOLE_SEND)
            return _state.backend.console_send
                       ? _state.backend.console_send(_state.context, static_cast<uint8_t>(argument))
                       : -SYLE_GUEST_ENOTSUP;
        if (operation == SYLE_GUEST_CONSOLE_RECV)
            return _state.backend.console_recv ? _state.backend.console_recv(_state.context) : -SYLE_GUEST_ENOTSUP;
        if (operation == SYLE_GUEST_START || operation == SYLE_GUEST_STEP) {
            if (operation == SYLE_GUEST_STEP
                    ? _state.state != SYLE_GUEST_RUNNING
                    : (_state.state != SYLE_GUEST_READY && _state.state != SYLE_GUEST_STOPPED &&
                       _state.state != SYLE_GUEST_POWERED_OFF))
                return -SYLE_GUEST_ESTATE;
            if (operation == SYLE_GUEST_STEP) {
                for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i)
                    if (auto *c = cpu(i); c && c->stopped())
                        return -SYLE_GUEST_ESTATE;
            }
            if (operation == SYLE_GUEST_START) {
                for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i) {
                    auto *c = cpu(i);
                    if (c && !c->resume()) {
                        for (unsigned j = 0; j < SYLE_GUEST_MAX_VCPUS; ++j)
                            if (auto *other = cpu(j))
                                other->request_stop();
                        _state.state = SYLE_GUEST_QUARANTINED;
                        return -SYLE_GUEST_EQUARANTINED;
                    }
                }
            }
            if (operation == SYLE_GUEST_START && _clock.started() && _clock.paused()) {
                if (!_clock.resume()) {
                    for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i)
                        if (auto *c = cpu(i))
                            c->request_stop();
                    _state.state = SYLE_GUEST_QUARANTINED;
                    return -SYLE_GUEST_EQUARANTINED;
                }
            }
            int result;
            {
                detail::busy_scope execution_callback(_backend_active);
                result = _state.backend.start(_state.context);
            }
            if (result == SYLE_GUEST_POWERED_OFF) {
                _state.state = SYLE_GUEST_POWERED_OFF;
                return result;
            }
            if (result) {
                _state.state = SYLE_GUEST_QUARANTINED;
                return -SYLE_GUEST_EBACKEND;
            }
            _state.state = SYLE_GUEST_RUNNING;
            return 0;
        }
        if (_state.state == SYLE_GUEST_STOPPED)
            return 0;
        if (_state.state != SYLE_GUEST_RUNNING)
            return -SYLE_GUEST_ESTATE;
        if (_state.backend.stop(_state.context)) {
            _state.state = SYLE_GUEST_QUARANTINED;
            return -SYLE_GUEST_EQUARANTINED;
        }
        for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i)
            if (auto *c = cpu(i))
                c->request_stop();
        if (_clock.started() && !_clock.paused() && !_clock.pause()) {
            _state.state = SYLE_GUEST_QUARANTINED;
            return -SYLE_GUEST_EQUARANTINED;
        }
        _state.state = SYLE_GUEST_STOPPED;
        return 0;
    }

    int64_t vm::call(uint64_t caller, uint64_t operation, uint64_t handle, uint64_t argument) noexcept {
        if (!caller || caller != _state.manager)
            return -SYLE_GUEST_EPERM;
        if (_state.busy)
            return -SYLE_GUEST_EBUSY;
        detail::busy_scope busy(_state.busy);
        return call_locked(operation, handle, argument);
    }

    int64_t vm::owner_exit(uint64_t caller) noexcept {
        if (!caller || caller != _state.manager)
            return -SYLE_GUEST_EPERM;
        if (_state.busy)
            return -SYLE_GUEST_EBUSY;
        int64_t result;
        {
            detail::busy_scope busy(_state.busy);
            result = _state.state == SYLE_GUEST_EMPTY ? 0 : dispose();
        }
        if (!result)
            _state.manager = 0;
        return result;
    }

    bool vm::bind_execution(const vm_run_ops &ops, uint64_t budget) noexcept {
        if (_state.busy || _step_tx.is_busy() || !budget || !ops.round)
            return false;
        if (_run_budget)
            return _run_budget == budget && _run_ops.context == ops.context && _run_ops.begin == ops.begin &&
                   _run_ops.round == ops.round && _run_ops.completion_allowance == ops.completion_allowance;
        _run_ops = ops;
        _run_budget = budget;
        return true;
    }

    vm_run_result vm::drive(const vm_run_ops &operations, uint64_t budget) noexcept {
        vm_run_result result{VM_ROUND_FAILED, 0};
        if (_step_tx.is_busy()) {
            _step_tx.latch_failed();
            return result;
        }
        if (!budget || !operations.round || _step_tx.is_failed() || (_state.busy && !_backend_active))
            return result;
        const auto ops = operations;
        detail::busy_scope management_busy(_state.busy);
        detail::atomic_tx_guard execution(_step_tx, 0);
        if (!execution.admitted() || (ops.begin && !ops.begin(ops.context)) || _step_tx.is_failed())
            return result;
        while (result.consumed < budget) {
            const uint64_t remaining = budget - result.consumed;
            uint64_t used = 0;
            const auto outcome = ops.round(ops.context, remaining, &used);
            const bool idle_zero = (outcome == VM_ROUND_IDLE && used == 0);
            if (_step_tx.is_failed() || (!used && !idle_zero) || used > UINT64_MAX - result.consumed ||
                (used > remaining && used - remaining > ops.completion_allowance) || outcome < VM_ROUND_CONTINUE ||
                outcome >= VM_ROUND_FAILED)
                return result;
            result.consumed += used;
            if (outcome != VM_ROUND_CONTINUE) {
                result.outcome = outcome;
                execution.commit();
                return result;
            }
        }
        result.outcome = VM_ROUND_YIELD;
        execution.commit();
        return result;
    }

    vm_run_result vm::step(uint64_t budget_slices, uint32_t cpu_count, vm_scheduler::runnable_fn is_runnable,
                           slice_fn run_slice, void *ctx) noexcept {
        if (!budget_slices || !cpu_count || cpu_count > SYLE_GUEST_MAX_VCPUS || !is_runnable || !run_slice)
            return {VM_ROUND_FAILED, 0};

        struct step_adapter {
                vm_scheduler *scheduler;
                const detail::atomic_tx_state *step_tx;
                uint32_t cpu_count;
                vm_scheduler::runnable_fn is_runnable;
                slice_fn run_slice;
                void *ctx;
        } adapter{&_scheduler, &_step_tx, cpu_count, is_runnable, run_slice, ctx};

        auto round = [](void *raw, uint64_t, uint64_t *used) -> vm_round_outcome {
            auto &a = *static_cast<step_adapter *>(raw);
            const uint32_t id = a.scheduler->pick_next(a.cpu_count, a.is_runnable, a.ctx);
            if (a.step_tx->is_failed())
                return VM_ROUND_FAILED;
            if (id == vm_scheduler::invalid_cpu) {
                *used = 0;
                return VM_ROUND_IDLE;
            }
            const auto outcome = a.run_slice(a.ctx, id);
            *used = 1;
            if (outcome == slice_outcome::pause_spin) {
                a.scheduler->note_pause_exit(id, 1);
                return VM_ROUND_CONTINUE;
            }
            if (outcome == slice_outcome::continue_run)
                return VM_ROUND_CONTINUE;
            if (outcome == slice_outcome::powered_off)
                return VM_ROUND_POWER_OFF;
            if (outcome == slice_outcome::reset_requested)
                return VM_ROUND_RESET;
            return VM_ROUND_FAILED;
        };

        const vm_run_ops ops{&adapter, nullptr, round, 0};
        return drive(ops, budget_slices);
    }

    vm_run_result vm::step_exits(uint64_t budget_slices, uint32_t cpu_count, vm_scheduler::runnable_fn is_runnable,
                                 fetch_exit_fn fetch_exit, void *ctx) noexcept {
        if (!fetch_exit || !_dispatcher.bound() || _dispatcher.failed())
            return {VM_ROUND_FAILED, 0};

        struct forward_ctx {
                vm *self;
                vm_scheduler::runnable_fn is_runnable;
                fetch_exit_fn fetch_exit;
                void *user_ctx;
        } fc{this, is_runnable, fetch_exit, ctx};

        auto runnable = [](void *raw, uint32_t cpu_id) noexcept {
            const auto &f = *static_cast<const forward_ctx *>(raw);
            return f.is_runnable(f.user_ctx, cpu_id);
        };
        auto run_slice = [](void *raw, uint32_t cpu_id) noexcept {
            auto &f = *static_cast<forward_ctx *>(raw);
            vm_exit_info info{};
            info.cpu_id = cpu_id;
            if (!f.fetch_exit(f.user_ctx, cpu_id, info))
                return slice_outcome::faulted;
            info.cpu_id = cpu_id;
            return exit_dispatcher::to_slice_outcome(f.self->_dispatcher.dispatch(info));
        };
        return step(budget_slices, cpu_count, runnable, run_slice, &fc);
    }

}  // namespace syle
