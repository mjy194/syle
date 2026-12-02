#ifndef SYLE_VCPU_LAPIC_HANDOFF_H
#define SYLE_VCPU_LAPIC_HANDOFF_H
#include "../guest_apic.h"
#include "../firmware_timer_irq_session.h"

/* Serialized preparation only. The caller must stop entry and other device
 * accesses, include PIC/window transactions in delivery_inflight, and keep
 * the old owner masked after success. This does not retire that owner or
 * publish a runtime mode: VMCS/shadow setup and instruction commit remain
 * caller-owned. On subsequent failure, stop execution rather than reenter
 * either model with partially committed hardware state.
 *
 * Copies the register bank and converts the fixed firmware countdown to the
 * programmable timer's units without restarting its phase. Inputs and target
 * must be distinct. Rejection leaves all inputs and target unchanged. */
bool firmware_lapic_prepare_handoff(struct guest_apic *target,
    const struct guest_apic *source, const struct ftis_session *session,
    uint64_t clock_origin, bool delivery_inflight);
#endif
