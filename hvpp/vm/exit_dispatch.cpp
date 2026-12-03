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

    vm_exit_action exit_dispatcher::dispatch(const vm_exit_info &info) noexcept {
        if (!_bound || _tx.is_failed())
            return VM_EXIT_FAULT;
        detail::atomic_tx_guard guard(_tx, info.owner_cpu);
        if (!guard.admitted())
            return VM_EXIT_FAULT;
        const vm_exit_action action = syle_vm_dispatch_exit(&_handlers, &info);
        if (_tx.is_failed() || action == VM_EXIT_FAULT)
            return VM_EXIT_FAULT;
        guard.commit();
        return action;
    }

}  // namespace syle
