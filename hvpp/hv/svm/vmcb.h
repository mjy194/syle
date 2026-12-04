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

    struct syle_vmcb_page {
            uint8_t bytes[4096];
    };

#ifdef __cplusplus
    }
#endif
#endif /* SYLE_HV_SVM_VMCB_H */
