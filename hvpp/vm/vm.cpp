#include "vm.hpp"

#include <limits.h>

#include "../support/busy_scope.hpp"

namespace syle {

    vm::~vm() noexcept {
        if (!_runtime.close() || _state.busy || _state.state != SYLE_GUEST_EMPTY || _owned_devices.get() ||
            _memory.get())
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

    bool vm::teardown_owned_devices() noexcept {
        if (auto *dev = _owned_devices.get(); dev && !dev->retire())
            return false;
        _bus_binding.unbind(_bus);
        _bus_binding = {};
        _owned_devices.reset();
        _devices = nullptr;
        _irq_sink = {};
        return true;
    }

    void vm::stop_cpus() noexcept {
        for (unsigned id = 0; id < SYLE_GUEST_MAX_VCPUS; ++id)
            if (auto *current = cpu(id))
                current->request_stop();
    }

    bool vm::unbind_memory() noexcept {
        auto *m = _memory.get();
        if (!m)
            return true;
        if (_step_tx.is_busy() || _state.state == SYLE_GUEST_RUNNING || !m->closed())
            return false;
        stop_cpus();
        if (!_runtime.close())
            return false;
        _memory.reset();
        return true;
    }

    bool vm::unbind_devices() noexcept {
        stop_cpus();
        if (!_runtime.close())
            return false;
        return teardown_owned_devices();
    }

    void vm::initialize(uint64_t manager, const guest_backend *backend, void *context) noexcept {
        _run_ops = {};
        _run_budget = 0;
        _irq.reset();
        for (unsigned id = 0; id < SYLE_GUEST_MAX_VCPUS; ++id)
            if (cpu(id))
                _irq.admit_cpu(id);
        _state = {};
        _quarantine = quarantine_stage::none;
        _state.manager = manager;
        _state.context = context;
        if (backend && backend->prepare && backend->start && backend->stop && backend->release && manager) {
            _state.backend = *backend;
            _state.configured = true;
        }
    }

    int64_t vm::stop_locked(bool for_drain) noexcept {
        if (_state.state == SYLE_GUEST_STOPPED)
            return 0;
        if (_state.state == SYLE_GUEST_QUARANTINED &&
            (_quarantine == quarantine_stage::drain_retry || _quarantine == quarantine_stage::release_retry ||
             _quarantine == quarantine_stage::teardown_retry))
            return 0;
        const bool was_terminal =
            (_state.state == SYLE_GUEST_QUARANTINED && _quarantine == quarantine_stage::terminal);
        if (_state.backend.stop(_state.context)) {
            _state.state = SYLE_GUEST_QUARANTINED;
            if (!was_terminal)
                _quarantine = quarantine_stage::stop_retry;
            return -SYLE_GUEST_EQUARANTINED;
        }
        stop_cpus();
        // A failed clock cannot resume or become STOPPED, but must not permanently
        // block resource cleanup on a subsequent drain/dispose path.
        if (_clock.failed()) {
            _state.state = SYLE_GUEST_QUARANTINED;
            _quarantine = quarantine_stage::drain_retry;
            return for_drain ? 0 : -SYLE_GUEST_EQUARANTINED;
        }
        if (_clock.started() && !_clock.paused() && !_clock.pause()) {
            _state.state = SYLE_GUEST_QUARANTINED;
            if (!was_terminal)
                _quarantine = _clock.failed() ? quarantine_stage::drain_retry : quarantine_stage::stop_retry;
            return -SYLE_GUEST_EQUARANTINED;
        }
        if (was_terminal) {
            // Backend and clock are stopped, but runtime gate drain is not yet confirmed.
            _quarantine = quarantine_stage::drain_retry;
            return 0;
        }
        _quarantine = quarantine_stage::none;
        _state.state = SYLE_GUEST_STOPPED;
        return 0;
    }

    int64_t vm::stop_for_drain() noexcept {
        if (_state.busy)
            return -SYLE_GUEST_EBUSY;
        detail::busy_scope busy(_state.busy);
        if (!_state.configured || _state.state == SYLE_GUEST_EMPTY)
            return 0;
        if (_state.state == SYLE_GUEST_RUNNING || _state.state == SYLE_GUEST_QUARANTINED)
            return stop_locked(true);
        return 0;
    }

    int64_t vm::quiesce_locked() noexcept {
        if (_state.state == SYLE_GUEST_QUARANTINED &&
            (_quarantine == quarantine_stage::release_retry || _quarantine == quarantine_stage::teardown_retry))
            return 0;
        stop_cpus();
        if (!_runtime.close()) {
            _state.state = SYLE_GUEST_QUARANTINED;
            if (_quarantine != quarantine_stage::drain_retry)
                _quarantine = quarantine_stage::terminal;
            return -SYLE_GUEST_EQUARANTINED;
        }
        if (_state.state == SYLE_GUEST_RUNNING ||
            (_state.state == SYLE_GUEST_QUARANTINED &&
             (_quarantine == quarantine_stage::stop_retry || _quarantine == quarantine_stage::terminal))) {
            if (_state.backend.stop(_state.context)) {
                _state.state = SYLE_GUEST_QUARANTINED;
                _quarantine = quarantine_stage::terminal;
                return -SYLE_GUEST_EQUARANTINED;
            }
            if (_clock.started() && !_clock.paused() && !_clock.failed() && !_clock.pause()) {
                _state.state = SYLE_GUEST_QUARANTINED;
                _quarantine = quarantine_stage::terminal;
                return -SYLE_GUEST_EQUARANTINED;
            }
        }
        // Runtime gate is now closed; never leave state as START-resumable STOPPED.
        _state.state = SYLE_GUEST_QUARANTINED;
        _quarantine = quarantine_stage::release_retry;
        return 0;
    }

    int64_t vm::dispose() noexcept {
        const int64_t q = quiesce_locked();
        if (q)
            return q;
        if (_quarantine != quarantine_stage::teardown_retry) {
            if (_state.backend.release(_state.context)) {
                _state.state = SYLE_GUEST_QUARANTINED;
                _quarantine = quarantine_stage::release_retry;
                return -SYLE_GUEST_EQUARANTINED;
            }
            _scheduler.reset();
            _dispatcher.reset();
            _bus._exit_dispatch = nullptr;
            _step_tx.reset();
            _irq.clear_state();
            _clock.reset();
            _clock_adapter = {};
        }
        if (!_bus.try_close_all() || !teardown_owned_devices()) {
            _state.state = SYLE_GUEST_QUARANTINED;
            _quarantine = quarantine_stage::teardown_retry;
            return -SYLE_GUEST_EQUARANTINED;
        }
        _bus._tick_failed = false;
        for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i) {
            if (auto *c = _cpus[i].get()) {
                c->exc().reset();
                c->idle().reset();
            }
        }
        _quarantine = quarantine_stage::none;
        _state.state = SYLE_GUEST_EMPTY;
        _state.handle = 0;
        return 0;
    }

    int64_t vm::call_locked(uint64_t operation, uint64_t handle, uint64_t argument) noexcept {
        if (operation < SYLE_GUEST_CREATE || operation > SYLE_GUEST_CONSOLE_SPACE)
            return -SYLE_GUEST_EINVAL;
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
                _quarantine = quarantine_stage::terminal;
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
        if (_state.state == SYLE_GUEST_QUARANTINED) {
            if (operation == SYLE_GUEST_STOP && _quarantine == quarantine_stage::stop_retry && !_clock.failed())
                return stop_locked();
            return -SYLE_GUEST_EQUARANTINED;
        }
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
                        _quarantine = quarantine_stage::terminal;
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
                    _quarantine = quarantine_stage::terminal;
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
                _quarantine = quarantine_stage::terminal;
                return -SYLE_GUEST_EBACKEND;
            }
            _state.state = SYLE_GUEST_RUNNING;
            return 0;
        }
        if (_state.state == SYLE_GUEST_STOPPED)
            return 0;
        if (_state.state != SYLE_GUEST_RUNNING)
            return -SYLE_GUEST_ESTATE;
        return stop_locked();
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

    static bool valid_stages(const vm_run_ops &ops) noexcept {
        if (!ops.stages[0])
            return false;
        bool ended = false;
        for (auto stage : ops.stages) {
            if (!stage)
                ended = true;
            else if (ended)
                return false;
        }
        return true;
    }

    bool vm::bind_execution(const vm_run_ops &ops, uint64_t budget) noexcept {
        if (_state.busy || _step_tx.is_busy() || !budget || !valid_stages(ops))
            return false;
        if (_run_budget) {
            if (_run_budget != budget || _run_ops.context != ops.context || _run_ops.begin != ops.begin ||
                _run_ops.completion_allowance != ops.completion_allowance)
                return false;
            for (unsigned i = 0; i < VM_RUN_MAX_STAGES; ++i)
                if (_run_ops.stages[i] != ops.stages[i])
                    return false;
            return true;
        }
        _run_ops = ops;
        _run_budget = budget;
        return true;
    }

    vm_run_result vm::drive(const vm_run_ops &operations, uint64_t budget,
                            const detail::runtime_gate *admission, bool single_round) noexcept {
        vm_run_result result{VM_ROUND_FAILED, 0};
        if (_step_tx.is_busy()) {
            _step_tx.latch_failed();
            return result;
        }
        if (!budget || !valid_stages(operations) || _step_tx.is_failed() || (_state.busy && !_backend_active))
            return result;
        const auto ops = operations;
        detail::busy_scope management_busy(_state.busy);
        detail::atomic_tx_guard execution(_step_tx, 0);
        if (!execution.admitted() || (admission && !admission->accepting()) || (ops.begin && !ops.begin(ops.context)) ||
            _step_tx.is_failed() || (admission && !admission->accepting()))
            return result;
        while (result.consumed < budget) {
            if (admission && !admission->accepting())
                return result;
            const uint64_t remaining = budget - result.consumed;
            uint64_t used = 0;
            auto outcome = VM_ROUND_CONTINUE;
            for (auto stage : ops.stages) {
                if (!stage)
                    break;
                if (_step_tx.is_failed() || (admission && !admission->accepting()))
                    return result;
                const auto before = used;
                outcome = stage(ops.context, remaining, &used);
                if (used < before || used > UINT64_MAX - result.consumed ||
                    (used > remaining && used - remaining > ops.completion_allowance) || outcome < VM_ROUND_CONTINUE ||
                    outcome >= VM_ROUND_FAILED)
                    return result;
                if (outcome != VM_ROUND_CONTINUE)
                    break;
            }
            const bool idle_zero = (outcome == VM_ROUND_IDLE && used == 0);
            if (_step_tx.is_failed() || (admission && !admission->accepting()) || (!used && !idle_zero) ||
                used > UINT64_MAX - result.consumed ||
                (used > remaining && used - remaining > ops.completion_allowance) || outcome < VM_ROUND_CONTINUE ||
                outcome >= VM_ROUND_FAILED)
                return result;
            result.consumed += used;
            if (outcome != VM_ROUND_CONTINUE || single_round) {
                result.outcome = outcome;
                execution.commit();
                return result;
            }
        }
        result.outcome = VM_ROUND_YIELD;
        execution.commit();
        return result;
    }

    bool vm::running() const noexcept {
        return _runtime.accepting() && _state.state == SYLE_GUEST_RUNNING && !_step_tx.is_failed();
    }

    bool vm::run_round() noexcept {
        detail::runtime_reference reference(_runtime);
        return reference && (running() || _backend_active) &&
               drive(_run_ops, _run_budget, &_runtime, true).outcome != VM_ROUND_FAILED;
    }

    bool vm::stop() noexcept {
        if (_state.state == SYLE_GUEST_STOPPED)
            return true;
        return _state.state == SYLE_GUEST_RUNNING && call(_state.manager, SYLE_GUEST_STOP, _state.handle, 0) == 0;
    }

    bool vm::repeat(uint64_t generation, uint32_t limit, vm_run_slice_fn slice, void *context) noexcept {
        detail::runtime_reference reference(_runtime, generation);
        if (!reference || !_step_tx.is_busy() || _step_tx.is_failed())
            return false;
        if (_repeat_busy || !limit || !slice) {
            _step_tx.latch_failed();
            return false;
        }
        detail::busy_scope busy(_repeat_busy);
        for (uint32_t index = 0; index < limit; ++index) {
            if (!_runtime.accepting() || _step_tx.is_failed()) {
                _step_tx.latch_failed();
                return false;
            }
            const auto outcome = slice(context, index);
            if (!_runtime.accepting() || _step_tx.is_failed() ||
                (outcome != VM_ROUND_CONTINUE && outcome != VM_ROUND_YIELD)) {
                _step_tx.latch_failed();
                return false;
            }
            if (outcome == VM_ROUND_YIELD)
                return true;
        }
        return true;
    }

    bool vm::execute_entry(uint64_t generation, const vm_entry_ops &requested) noexcept {
        const vm_entry_ops ops = requested;
        detail::runtime_reference reference(_runtime, generation);
        if (!reference || !_step_tx.is_busy() || _step_tx.is_failed())
            return false;
        if (_entry_busy || !ops.execute || !ops.settle) {
            _step_tx.latch_failed();
            return false;
        }
        detail::busy_scope busy(_entry_busy);
        if (!ops.execute(ops.context)) {
            _step_tx.latch_failed();
            return false;
        }
        // Closing admission cannot cancel an already completed hardware entry's receipt.
        const bool settled = ops.settle(ops.context);
        if (!settled || !_runtime.accepting() || _step_tx.is_failed()) {
            _step_tx.latch_failed();
            return false;
        }
        return true;
    }

    bool vm::burst(uint64_t generation, const vm_burst_ops &requested, uint32_t limit, uint64_t &observed,
                   uint64_t &consumed) noexcept {
        const vm_burst_ops ops = requested;
        detail::runtime_reference reference(_runtime, generation);
        if (!reference || !_step_tx.is_busy() || _step_tx.is_failed())
            return false;
        if (_burst_busy || !ops.eligible || !ops.dispatch || !ops.enter) {
            _step_tx.latch_failed();
            return false;
        }
        detail::busy_scope busy(_burst_busy);
        for (uint32_t n = 0; n < limit; ++n) {
            if (!_runtime.accepting() || _step_tx.is_failed())
                return false;
            const bool eligible = ops.eligible(ops.context);
            if (!_runtime.accepting() || _step_tx.is_failed())
                return false;
            if (!eligible)
                return true;
            if (observed >= UINT64_MAX - 1 || consumed == UINT64_MAX || !ops.dispatch(ops.context)) {
                _step_tx.latch_failed();
                return false;
            }
            ++observed;
            ++consumed;
            if (!_runtime.accepting() || _step_tx.is_failed() || !ops.enter(ops.context)) {
                _step_tx.latch_failed();
                return false;
            }
        }
        return _runtime.accepting() && !_step_tx.is_failed();
    }

    vm_run_result vm::step(uint64_t budget_slices, uint32_t cpu_count, vm_scheduler::runnable_fn is_runnable,
                           slice_fn run_slice, void *ctx) noexcept {
        if (!budget_slices || !cpu_count || cpu_count > SYLE_GUEST_MAX_VCPUS || !is_runnable || !run_slice)
            return {VM_ROUND_FAILED, 0};

        detail::runtime_reference reference(_runtime);
        if (!reference)
            return {VM_ROUND_FAILED, 0};

        struct step_adapter {
                vm_scheduler *scheduler;
                const detail::atomic_tx_state *step_tx;
                const detail::runtime_gate *admission;
                uint32_t cpu_count;
                vm_scheduler::runnable_fn is_runnable;
                slice_fn run_slice;
                void *ctx;
        } adapter{&_scheduler, &_step_tx, &_runtime, cpu_count, is_runnable, run_slice, ctx};

        auto round = [](void *raw, uint64_t, uint64_t *used) -> vm_round_outcome {
            auto &a = *static_cast<step_adapter *>(raw);
            auto runnable = [](void *raw, uint32_t id) noexcept {
                auto &a = *static_cast<step_adapter *>(raw);
                if (a.step_tx->is_failed() || !a.admission->accepting())
                    return false;
                return a.is_runnable(a.ctx, id);
            };
            const uint32_t id = a.scheduler->pick_next(a.cpu_count, runnable, &a);
            if (a.step_tx->is_failed() || !a.admission->accepting())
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
            if (outcome == slice_outcome::yielded)
                return VM_ROUND_YIELD;
            if (outcome == slice_outcome::powered_off)
                return VM_ROUND_POWER_OFF;
            if (outcome == slice_outcome::reset_requested)
                return VM_ROUND_RESET;
            return VM_ROUND_FAILED;
        };

        const vm_run_ops ops{&adapter, nullptr, {round}, 0};
        return drive(ops, budget_slices, &_runtime);
    }

    bool vm::bind_exits_checked(uint64_t generation, const vm_exit_handlers &handlers) noexcept {
        if (!acquire_runtime(generation))
            return false;
        const bool ok = bind_exit_handlers(handlers);
        release_runtime();
        return ok;
    }

}  // namespace syle

extern "C" bool syle_vm_ctx_burst(syle_vm_handle handle, const vm_burst_ops *ops, uint32_t limit, uint64_t *observed,
                                  uint64_t *consumed) {
    return handle.owner && ops && observed && consumed &&
           static_cast<syle::vm *>(handle.owner)->burst(handle.generation, *ops, limit, *observed, *consumed);
}

extern "C" bool syle_vm_ctx_entry(syle_vm_handle handle, const vm_entry_ops *ops) {
    return handle.owner && ops && static_cast<syle::vm *>(handle.owner)->execute_entry(handle.generation, *ops);
}

extern "C" bool syle_vm_ctx_repeat(syle_vm_handle handle, uint32_t limit, vm_run_slice_fn slice, void *context) {
    return handle.owner && static_cast<syle::vm *>(handle.owner)->repeat(handle.generation, limit, slice, context);
}
