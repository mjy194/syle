#include "exit_dispatch.hpp"

namespace {

    syle_hv_exit_kind classify_default_vmx(uint32_t basic_reason) noexcept {
        switch (basic_reason) {
            case SYLE_EXIT_EXCEPTION_NMI: return SYLE_HV_EXIT_EXCEPTION_NMI;
            case SYLE_EXIT_EXTERNAL_IRQ: return SYLE_HV_EXIT_EXTERNAL_IRQ;
            case SYLE_EXIT_TRIPLE_FAULT: return SYLE_HV_EXIT_TRIPLE_FAULT;
            case SYLE_EXIT_IRQ_WINDOW: return SYLE_HV_EXIT_IRQ_WINDOW;
            case SYLE_EXIT_CPUID: return SYLE_HV_EXIT_CPUID;
            case SYLE_EXIT_HLT: return SYLE_HV_EXIT_HLT;
            case SYLE_EXIT_INVLPG: return SYLE_HV_EXIT_INVLPG;
            case SYLE_EXIT_RDPMC: return SYLE_HV_EXIT_RDPMC;
            case SYLE_EXIT_RDTSC: return SYLE_HV_EXIT_RDTSC;
            case SYLE_EXIT_VMCALL: return SYLE_HV_EXIT_HYPERCALL;
            case SYLE_EXIT_CR_ACCESS: return SYLE_HV_EXIT_CR_ACCESS;
            case SYLE_EXIT_DR_ACCESS: return SYLE_HV_EXIT_DR_ACCESS;
            case SYLE_EXIT_IO_INSN: return SYLE_HV_EXIT_IO;
            case SYLE_EXIT_RDMSR: return SYLE_HV_EXIT_RDMSR;
            case SYLE_EXIT_WRMSR: return SYLE_HV_EXIT_WRMSR;
            case SYLE_EXIT_MONITOR_TRAP: return SYLE_HV_EXIT_MONITOR_TRAP;
            case SYLE_EXIT_PAUSE: return SYLE_HV_EXIT_PAUSE;
            case SYLE_EXIT_TPR_THRESHOLD: return SYLE_HV_EXIT_TPR_THRESHOLD;
            case SYLE_EXIT_EPT_VIOLATION: return SYLE_HV_EXIT_STAGE2_FAULT;
            case SYLE_EXIT_EPT_MISCONFIG: return SYLE_HV_EXIT_STAGE2_MISCONFIG;
            case SYLE_EXIT_PREEMPTION_TIMER: return SYLE_HV_EXIT_PREEMPTION_TIMER;
            case SYLE_EXIT_WBINVD: return SYLE_HV_EXIT_WBINVD;
            case SYLE_EXIT_XSETBV: return SYLE_HV_EXIT_XSETBV;
            default:
                if ((basic_reason >= 19u && basic_reason <= 27u) || basic_reason == 50u || basic_reason == 53u)
                    return SYLE_HV_EXIT_VIRT_INSN;
                return SYLE_HV_EXIT_UNKNOWN;
        }
    }

    vm_exit_handler_fn select_handler(const vm_exit_handlers &h, syle_hv_exit_kind kind) noexcept {
        switch (kind) {
            case SYLE_HV_EXIT_IO: return h.on_io;
            case SYLE_HV_EXIT_STAGE2_FAULT: return h.on_mmio;
            case SYLE_HV_EXIT_CPUID: return h.on_cpuid;
            case SYLE_HV_EXIT_RDMSR: return h.on_rdmsr;
            case SYLE_HV_EXIT_WRMSR: return h.on_wrmsr;
            case SYLE_HV_EXIT_CR_ACCESS: return h.on_cr_access;
            case SYLE_HV_EXIT_HLT: return h.on_hlt;
            case SYLE_HV_EXIT_MONITOR_TRAP: return h.on_monitor_trap;
            case SYLE_HV_EXIT_TPR_THRESHOLD: return h.on_tpr_threshold;
            case SYLE_HV_EXIT_PAUSE: return h.on_pause;
            case SYLE_HV_EXIT_EXCEPTION_NMI: return h.on_exception;
            case SYLE_HV_EXIT_EXTERNAL_IRQ: return h.on_external_irq;
            case SYLE_HV_EXIT_IRQ_WINDOW: return h.on_irq_window;
            case SYLE_HV_EXIT_PREEMPTION_TIMER: return h.on_preemption_timer;
            case SYLE_HV_EXIT_INVLPG: return h.on_invlpg;
            case SYLE_HV_EXIT_RDPMC: return h.on_rdpmc;
            case SYLE_HV_EXIT_RDTSC: return h.on_rdtsc;
            case SYLE_HV_EXIT_DR_ACCESS: return h.on_dr_access;
            case SYLE_HV_EXIT_WBINVD: return h.on_wbinvd;
            case SYLE_HV_EXIT_XSETBV: return h.on_xsetbv;
            case SYLE_HV_EXIT_VIRT_INSN: return h.on_vmx_instruction;
            default: return nullptr;
        }
    }

    vm_exit_action dispatch_classified(const vm_exit_handlers &handlers, const vm_exit_info &info,
                                       syle_hv_exit_kind kind) noexcept {
        vm_exit_handler_fn fn = select_handler(handlers, kind);
        if (!fn)
            fn = handlers.on_fallback;
        if (!fn)
            return VM_EXIT_UNHANDLED;
        const vm_exit_action action = fn(handlers.ctx, &info);
        if (action < VM_EXIT_CONTINUE || action > VM_EXIT_FAULT)
            return VM_EXIT_FAULT;
        return action;
    }

}  // namespace

extern "C" vm_exit_action syle_vm_dispatch_exit(const vm_exit_handlers *handlers, const vm_exit_info *info) {
    if (!handlers || !info)
        return VM_EXIT_FAULT;
    const syle_hv_exit_kind kind = classify_default_vmx(info->reason & 0xffffu);
    return dispatch_classified(*handlers, *info, kind);
}

namespace syle {

    vm_exit_action exit_dispatcher::dispatch(const vm_exit_info &info) noexcept {
        if (!_bound || _tx.is_failed())
            return VM_EXIT_FAULT;
        detail::atomic_tx_guard guard(_tx, info.owner_cpu);
        if (!guard.admitted())
            return VM_EXIT_FAULT;
        const syle_hv_exit_kind kind = (_backend && _backend->classify_exit)
                                           ? _backend->classify_exit(info.reason)
                                           : classify_default_vmx(info.reason & 0xffffu);
        const vm_exit_action action = dispatch_classified(_handlers, info, kind);
        if (_tx.is_failed() || action == VM_EXIT_FAULT)
            return VM_EXIT_FAULT;
        guard.commit();
        return action;
    }

}  // namespace syle
