#ifndef SYLE_HV_EXIT_KIND_H
#define SYLE_HV_EXIT_KIND_H

#include <stdint.h>

#ifdef __cplusplus
    extern "C" {
#endif

    /* Vendor-neutral hardware exit classification shared by HV backends and VM dispatch.
     * Raw Intel VMX exit reasons and AMD SVM VMEXIT codes are normalized at the HV boundary. */
    enum syle_hv_exit_kind {
        SYLE_HV_EXIT_UNKNOWN = 0,
        SYLE_HV_EXIT_EXCEPTION_NMI,
        SYLE_HV_EXIT_EXTERNAL_IRQ,
        SYLE_HV_EXIT_TRIPLE_FAULT,
        SYLE_HV_EXIT_IRQ_WINDOW,
        SYLE_HV_EXIT_CPUID,
        SYLE_HV_EXIT_HLT,
        SYLE_HV_EXIT_INVLPG,
        SYLE_HV_EXIT_RDPMC,
        SYLE_HV_EXIT_RDTSC,
        SYLE_HV_EXIT_HYPERCALL,
        SYLE_HV_EXIT_CR_ACCESS,
        SYLE_HV_EXIT_DR_ACCESS,
        SYLE_HV_EXIT_IO,
        SYLE_HV_EXIT_RDMSR,
        SYLE_HV_EXIT_WRMSR,
        SYLE_HV_EXIT_MONITOR_TRAP,
        SYLE_HV_EXIT_PAUSE,
        SYLE_HV_EXIT_TPR_THRESHOLD,
        SYLE_HV_EXIT_STAGE2_FAULT,
        SYLE_HV_EXIT_STAGE2_MISCONFIG,
        SYLE_HV_EXIT_PREEMPTION_TIMER,
        SYLE_HV_EXIT_WBINVD,
        SYLE_HV_EXIT_XSETBV,
        SYLE_HV_EXIT_VIRT_INSN
    };

#ifdef __cplusplus
    }
#endif
#endif /* SYLE_HV_EXIT_KIND_H */
