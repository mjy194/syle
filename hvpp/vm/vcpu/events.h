#ifndef SYLE_VM_VCPU_EVENTS_H
#define SYLE_VM_VCPU_EVENTS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
    extern "C" {
#endif

    /* Resident per-vCPU records, current exclusive VMCS and no callback reentry.
     * Staging reserves the shared entry slot. Settle only after a proven exit;
     * partial field writes poison the record and forbid replay/continued entry.
     * These are Guest injection receipts, not outward-facing VM-exit events. */
    struct guest_apic;

    /* 1. LAPIC Fixed IRQ / NMI staging & exit commit */
    struct vcpu_event_commit {
            bool busy, failed;
            unsigned vector;
    };

    /* Fixed IPIs can use vectors 0x10 through 0x1f. Device sources apply their own limits. */
    static inline bool vcpu_lapic_irq_vector_valid(unsigned vector) {
        return vector >= 0x10 && vector <= 0xff;
    }

    bool vcpu_event_stage_irq(struct vcpu_event_commit *, struct guest_apic *, unsigned vector, void *context,
                              bool (*write)(void *, uint32_t, uint64_t));
    bool vcpu_event_stage_nmi(struct vcpu_event_commit *, struct guest_apic *, void *context,
                              bool (*write)(void *, uint32_t, uint64_t));
    bool vcpu_event_commit(struct vcpu_event_commit *, struct guest_apic *, unsigned vector, bool host_safe_exit,
                           uint64_t reason, uint64_t vectoring, void *context,
                           bool (*clear)(void *, uint32_t, uint64_t));

    /* 2. #GP(0) injection & completion */
    struct vcpu_gp_event {
            bool pending, failed, busy;
    };

    bool vcpu_gp_stage(struct vcpu_gp_event *, uint64_t flags, void *, bool (*)(void *, uint32_t, uint64_t));
    bool vcpu_gp_entry(struct vcpu_gp_event *, void *, bool (*)(void *, uint32_t, uint64_t *));
    bool vcpu_gp_complete(struct vcpu_gp_event *, bool proven, uint32_t vectoring, uint32_t interruption, void *,
                          bool (*)(void *, uint32_t, uint64_t));

    /* 3. Debugger #PF interception & reinjection */
    struct vcpu_debug_pf {
            bool armed, pending, failed, busy;
            uint32_t error;
    };

    bool vcpu_debug_pf_configure(struct vcpu_debug_pf *s, bool wanted, void *ctx,
                                 bool (*read)(void *, uint32_t, uint64_t *), bool (*write)(void *, uint32_t, uint64_t));
    bool vcpu_debug_pf_stage(struct vcpu_debug_pf *s, uint64_t flags, uint32_t error, void *ctx,
                             bool (*write)(void *, uint32_t, uint64_t));
    bool vcpu_debug_pf_entry(struct vcpu_debug_pf *, void *, bool (*)(void *, uint32_t, uint64_t *));
    bool vcpu_debug_pf_complete(struct vcpu_debug_pf *s, bool proven, uint64_t vector, void *ctx,
                                bool (*write)(void *, uint32_t, uint64_t));

#ifdef __cplusplus
    }
#endif

#endif /* SYLE_VM_VCPU_EVENTS_H */
