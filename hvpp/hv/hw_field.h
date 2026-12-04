#ifndef SYLE_HV_HW_FIELD_H
#define SYLE_HV_HW_FIELD_H

#include <stdint.h>

#ifdef __cplusplus
    extern "C" {
#endif

    /* Vendor-neutral logical hardware control-block field identifiers.
     * Backends translate these to Intel VMCS encodings or AMD VMCB offsets. */
    enum syle_hw_field {
        SYLE_HW_FIELD_INVALID = 0,
        SYLE_HW_GUEST_RIP,
        SYLE_HW_GUEST_RSP,
        SYLE_HW_GUEST_RFLAGS,
        SYLE_HW_GUEST_CR0,
        SYLE_HW_GUEST_CR3,
        SYLE_HW_GUEST_CR4,
        SYLE_HW_GUEST_EFER,
        SYLE_HW_GUEST_CS_SELECTOR,
        SYLE_HW_GUEST_CS_AR,
        SYLE_HW_GUEST_CS_BASE,
        SYLE_HW_GUEST_DR7,
        SYLE_HW_GUEST_PAT,
        SYLE_HW_GUEST_INTERRUPTIBILITY,
        SYLE_HW_GUEST_ACTIVITY_STATE,
        SYLE_HW_GUEST_PENDING_DEBUG,
        SYLE_HW_ENTRY_INTR_INFO,
        SYLE_HW_EXIT_REASON,
        SYLE_HW_EXIT_QUALIFICATION,
        SYLE_HW_EXIT_INSN_LEN,
        SYLE_HW_EXIT_INTR_INFO,
        SYLE_HW_IDT_VECTORING_INFO,
        SYLE_HW_PIN_CONTROLS,
        SYLE_HW_PRIMARY_CONTROLS,
        SYLE_HW_SECONDARY_CONTROLS,
        SYLE_HW_PREEMPTION_TIMER,
        SYLE_HW_CR0_MASK,
        SYLE_HW_CR0_SHADOW,
        SYLE_HW_CR4_MASK,
        SYLE_HW_CR4_SHADOW,
        SYLE_HW_FIELD_COUNT
    };

#ifdef __cplusplus
    }
#endif
#endif /* SYLE_HV_HW_FIELD_H */
