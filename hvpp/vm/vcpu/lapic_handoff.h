#ifndef SYLE_VCPU_LAPIC_HANDOFF_H
#define SYLE_VCPU_LAPIC_HANDOFF_H

#ifdef __cplusplus
    extern "C" {
#endif

#include "../../../hv/firmware_timer_irq_session.h"
#include "../../../hv/guest_apic.h"

    /* Serialized preparation only. Copies the register bank and converts the fixed
     * firmware countdown to the programmable timer's units without restarting its
     * phase. Inputs and target must be distinct. Rejection leaves all state unchanged. */
    bool firmware_lapic_prepare_handoff(struct guest_apic *target, const struct guest_apic *source,
                                        const struct ftis_session *session, uint64_t clock_origin,
                                        bool delivery_inflight);

#ifdef __cplusplus
    }
#endif

#endif
