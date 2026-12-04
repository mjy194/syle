#ifndef SYLE_HV_SVM_VMCB_H
#define SYLE_HV_SVM_VMCB_H

#include <stdint.h>

#ifdef __cplusplus
    extern "C" {
#endif

    /* AMD APM Vol. 2 Appendix B: VMCB Control & State-Save Area byte offsets. */
    enum syle_vmcb_offset {
        SYLE_VMCB_INTERCEPT_CR = 0x000u,
        SYLE_VMCB_INTERCEPT_MISC1 = 0x00cu,
        SYLE_VMCB_INTERCEPT_MISC2 = 0x010u,
        SYLE_VMCB_INTERRUPT_SHADOW = 0x040u,
        SYLE_VMCB_ASID = 0x058u,
        SYLE_VMCB_TLB_CONTROL = 0x05cu,
        SYLE_VMCB_EXITCODE = 0x070u,
        SYLE_VMCB_EXITINFO1 = 0x078u,
        SYLE_VMCB_EXITINFO2 = 0x080u,
        SYLE_VMCB_EXITINTINFO = 0x088u,
        SYLE_VMCB_NP_ENABLE = 0x090u,
        SYLE_VMCB_EVENTINJ = 0x0a8u,
        SYLE_VMCB_N_CR3 = 0x0b0u,
        SYLE_VMCB_CS_SELECTOR = 0x410u,
        SYLE_VMCB_CS_ATTRIB = 0x412u,
        SYLE_VMCB_CS_BASE = 0x418u,
        SYLE_VMCB_EFER = 0x4d0u,
        SYLE_VMCB_CR4 = 0x548u,
        SYLE_VMCB_CR3 = 0x550u,
        SYLE_VMCB_CR0 = 0x558u,
        SYLE_VMCB_DR7 = 0x560u,
        SYLE_VMCB_RFLAGS = 0x570u,
        SYLE_VMCB_RIP = 0x578u,
        SYLE_VMCB_RSP = 0x5d8u,
        SYLE_VMCB_G_PAT = 0x668u
    };

    /* AMD APM Vol. 2 Appendix C: SVM Intercept Exit Codes. */
    enum syle_svm_exit_code {
        SYLE_SVM_EXIT_CR0_READ = 0x000u,
        SYLE_SVM_EXIT_CR15_WRITE = 0x01fu,
        SYLE_SVM_EXIT_DR0_READ = 0x020u,
        SYLE_SVM_EXIT_DR15_WRITE = 0x03fu,
        SYLE_SVM_EXIT_EXCP_FIRST = 0x040u,
        SYLE_SVM_EXIT_EXCP_LAST = 0x05fu,
        SYLE_SVM_EXIT_INTR = 0x060u,
        SYLE_SVM_EXIT_NMI = 0x061u,
        SYLE_SVM_EXIT_VINTR = 0x064u,
        SYLE_SVM_EXIT_RDTSC = 0x06eu,
        SYLE_SVM_EXIT_RDPMC = 0x06fu,
        SYLE_SVM_EXIT_CPUID = 0x072u,
        SYLE_SVM_EXIT_PAUSE = 0x077u,
        SYLE_SVM_EXIT_HLT = 0x078u,
        SYLE_SVM_EXIT_INVLPG = 0x079u,
        SYLE_SVM_EXIT_IOIO = 0x07bu,
        SYLE_SVM_EXIT_MSR = 0x07cu,
        SYLE_SVM_EXIT_SHUTDOWN = 0x07fu,
        SYLE_SVM_EXIT_VMRUN = 0x080u,
        SYLE_SVM_EXIT_VMMCALL = 0x081u,
        SYLE_SVM_EXIT_VMLOAD = 0x082u,
        SYLE_SVM_EXIT_VMSAVE = 0x083u,
        SYLE_SVM_EXIT_STGI = 0x084u,
        SYLE_SVM_EXIT_CLGI = 0x085u,
        SYLE_SVM_EXIT_SKINIT = 0x086u,
        SYLE_SVM_EXIT_INVLPGA = 0x088u,
        SYLE_SVM_EXIT_WBINVD = 0x089u,
        SYLE_SVM_EXIT_XSETBV = 0x08du,
        SYLE_SVM_EXIT_NPF = 0x400u
    };

    enum syle_svm_msr {
        SYLE_SVM_MSR_VM_CR = 0xc0010114u,
        SYLE_SVM_MSR_VM_HSAVE_PA = 0xc0010117u
    };

    struct syle_vmcb_page {
            uint8_t bytes[4096];
    };

#ifdef __cplusplus
    }
#endif
#endif /* SYLE_HV_SVM_VMCB_H */
