#include "exit_dispatch.hpp"

namespace {

    vm_exit_handler_fn select_handler(const vm_exit_handlers &h, uint32_t basic_reason) noexcept {
        switch (basic_reason) {
            case SYLE_EXIT_IO_INSN:
                return h.on_io;
            case SYLE_EXIT_EPT_VIOLATION:
                return h.on_mmio;
            case SYLE_EXIT_CPUID:
                return h.on_cpuid;
            case SYLE_EXIT_RDMSR:
                return h.on_rdmsr;
            case SYLE_EXIT_WRMSR:
                return h.on_wrmsr;
            case SYLE_EXIT_CR_ACCESS:
                return h.on_cr_access;
            case SYLE_EXIT_HLT:
                return h.on_hlt;
            case SYLE_EXIT_MONITOR_TRAP:
                return h.on_monitor_trap;
            case SYLE_EXIT_TPR_THRESHOLD:
                return h.on_tpr_threshold;
            case SYLE_EXIT_PAUSE:
                return h.on_pause;
            case SYLE_EXIT_EXCEPTION_NMI:
                return h.on_exception;
            case SYLE_EXIT_EXTERNAL_IRQ:
                return h.on_external_irq;
            case SYLE_EXIT_IRQ_WINDOW:
                return h.on_irq_window;
            case SYLE_EXIT_PREEMPTION_TIMER:
                return h.on_preemption_timer;
            case SYLE_EXIT_INVLPG:
                return h.on_invlpg;
            case SYLE_EXIT_RDPMC:
                return h.on_rdpmc;
            case SYLE_EXIT_RDTSC:
                return h.on_rdtsc;
            case SYLE_EXIT_DR_ACCESS:
                return h.on_dr_access;
            case SYLE_EXIT_WBINVD:
                return h.on_wbinvd;
            case SYLE_EXIT_XSETBV:
                return h.on_xsetbv;
            case 19:
            case 20:
            case 21:
            case 22:
            case 23:
            case 24:
            case 25:
            case 26:
            case 27:
            case 50:
            case 53:
                return h.on_vmx_instruction;
            default:
                return nullptr;
        }
    }

}  // namespace

extern "C" vm_exit_action syle_vm_dispatch_exit(const vm_exit_handlers *handlers, const vm_exit_info *info) {
    if (!handlers || !info)
        return VM_EXIT_FAULT;
    const uint32_t basic_reason = info->reason & 0xffffu;
    vm_exit_handler_fn fn = select_handler(*handlers, basic_reason);
    if (!fn)
        fn = handlers->on_fallback;
    if (!fn)
        return VM_EXIT_UNHANDLED;
    const vm_exit_action action = fn(handlers->ctx, info);
    if (action < VM_EXIT_CONTINUE || action > VM_EXIT_FAULT)
        return VM_EXIT_FAULT;
    return action;
}

namespace syle {

    namespace {

        bool is_nested_insn_reason(uint32_t basic_reason) noexcept {
            return (basic_reason >= 19u && basic_reason <= 27u) || basic_reason == 50u || basic_reason == 53u;
        }

    }  // namespace

    vm_exit_action exit_dispatcher::dispatch(const vm_exit_info &info) noexcept {
        if (!_bound || _tx.is_failed())
            return VM_EXIT_FAULT;
        detail::atomic_tx_guard guard(_tx, info.owner_cpu);
        if (!guard.admitted())
            return VM_EXIT_FAULT;
        const uint32_t basic_reason = info.reason & 0xffffu;
        if (_nested_bound && is_nested_insn_reason(basic_reason) && _nested.handle_insn) {
            const syle_nested_status st =
                _nested.handle_insn(_nested.ctx, info.cpu_id, basic_reason, info.rip, info.insn_len,
                                    info.qualification, info.guest_rflags);
            if (st == SYLE_NESTED_CONTINUE) {
                if (_tx.is_failed())
                    return VM_EXIT_FAULT;
                guard.commit();
                return VM_EXIT_CONTINUE;
            }
            if (st == SYLE_NESTED_YIELD) {
                if (_tx.is_failed())
                    return VM_EXIT_FAULT;
                guard.commit();
                return VM_EXIT_YIELD;
            }
            if (st == SYLE_NESTED_FAULT)
                return VM_EXIT_FAULT;
        }
        const vm_exit_action action = syle_vm_dispatch_exit(&_handlers, &info);
        if (_tx.is_failed() || action == VM_EXIT_FAULT)
            return VM_EXIT_FAULT;
        guard.commit();
        return action;
    }

    syle_nested_status exit_dispatcher::dispatch_nested_msr(uint32_t cpu_id, uint32_t msr, bool write,
                                                            uint64_t &value) noexcept {
        if (!_nested_bound || _tx.is_failed())
            return SYLE_NESTED_NOT_HANDLED;
        if (_nested.is_msr_supported && !_nested.is_msr_supported(_nested.ctx, msr))
            return SYLE_NESTED_NOT_HANDLED;
        if (!_nested.handle_msr)
            return SYLE_NESTED_NOT_HANDLED;
        return _nested.handle_msr(_nested.ctx, cpu_id, msr, write, &value);
    }

    syle_nested_status exit_dispatcher::enter_nested_slice(uint32_t cpu_id, uint64_t budget,
                                                           uint64_t &consumed) noexcept {
        if (!_nested_bound || _tx.is_failed() || !_nested.enter_l2_slice)
            return SYLE_NESTED_NOT_HANDLED;
        return _nested.enter_l2_slice(_nested.ctx, cpu_id, budget, &consumed);
    }

    bool exit_dispatcher::quiesce_nested() noexcept {
        if (!_nested_bound)
            return true;
        if (_tx.is_busy()) {
            _tx.latch_failed();
            return false;
        }
        return !_nested.quiesce || _nested.quiesce(_nested.ctx);
    }

    bool exit_dispatcher::release_nested() noexcept {
        if (!_nested_bound)
            return true;
        if (_tx.is_busy()) {
            _tx.latch_failed();
            return false;
        }
        if (_nested.release && !_nested.release(_nested.ctx))
            return false;
        _nested = {};
        _nested_bound = false;
        return true;
    }

}  // namespace syle
