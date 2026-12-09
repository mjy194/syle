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
        SYLE_HW_ENTRY_ERROR_CODE,
        SYLE_HW_ENTRY_INSN_LEN,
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

    /* Default wire encoding helper for legacy C callbacks taking uint32_t field IDs.
     * Centralizes Intel VMCS encodings in hv/ so hvpp/vm/ contains zero raw hex magic numbers. */
    static inline uint32_t syle_hw_field_id(enum syle_hw_field field) {
        switch (field) {
            case SYLE_HW_GUEST_RIP: return 0x681eu;
            case SYLE_HW_GUEST_RSP: return 0x681cu;
            case SYLE_HW_GUEST_RFLAGS: return 0x6820u;
            case SYLE_HW_GUEST_CR0: return 0x6800u;
            case SYLE_HW_GUEST_CR3: return 0x6802u;
            case SYLE_HW_GUEST_CR4: return 0x6804u;
            case SYLE_HW_GUEST_EFER: return 0x2806u;
            case SYLE_HW_GUEST_CS_SELECTOR: return 0x0802u;
            case SYLE_HW_GUEST_CS_AR: return 0x4816u;
            case SYLE_HW_GUEST_CS_BASE: return 0x6808u;
            case SYLE_HW_GUEST_DR7: return 0x681au;
            case SYLE_HW_GUEST_PAT: return 0x2804u;
            case SYLE_HW_GUEST_INTERRUPTIBILITY: return 0x4824u;
            case SYLE_HW_GUEST_ACTIVITY_STATE: return 0x4826u;
            case SYLE_HW_GUEST_PENDING_DEBUG: return 0x6822u;
            case SYLE_HW_ENTRY_INTR_INFO: return 0x4016u;
            case SYLE_HW_ENTRY_ERROR_CODE: return 0x4018u;
            case SYLE_HW_ENTRY_INSN_LEN: return 0x401au;
            case SYLE_HW_EXIT_REASON: return 0x4402u;
            case SYLE_HW_EXIT_QUALIFICATION: return 0x6400u;
            case SYLE_HW_EXIT_INSN_LEN: return 0x440cu;
            case SYLE_HW_EXIT_INTR_INFO: return 0x4404u;
            case SYLE_HW_IDT_VECTORING_INFO: return 0x4408u;
            case SYLE_HW_PIN_CONTROLS: return 0x4000u;
            case SYLE_HW_PRIMARY_CONTROLS: return 0x4002u;
            case SYLE_HW_SECONDARY_CONTROLS: return 0x401eu;
            case SYLE_HW_PREEMPTION_TIMER: return 0x482eu;
            case SYLE_HW_CR0_MASK: return 0x6000u;
            case SYLE_HW_CR0_SHADOW: return 0x6004u;
            case SYLE_HW_CR4_MASK: return 0x6002u;
            case SYLE_HW_CR4_SHADOW: return 0x6006u;
            default: return 0u;
        }
    }

#ifdef __cplusplus
    }
#endif
#endif /* SYLE_HV_HW_FIELD_H */
