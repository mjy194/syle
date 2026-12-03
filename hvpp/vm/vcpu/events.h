#ifndef SYLE_VCPU_EVENT_COMMIT_H
#define SYLE_VCPU_EVENT_COMMIT_H
#ifdef __cplusplus
extern "C" {
#endif
#include <stdbool.h>
#include <stdint.h>
struct guest_apic;

struct vcpu_event_commit { bool busy, failed; unsigned vector; };
/* vector is zero when no entry event is reserved, 2 for NMI, or 32..255 for
 * a fixed interrupt. The same slot cannot hold both kinds of event. */
/* Caller has checked IF/blocking and an empty entry slot. The requested vector
 * must still be the LAPIC's selected interrupt. Success records the vector,
 * leaving IRR pending until the matching real-exit receipt is committed. */
bool vcpu_event_stage_irq(struct vcpu_event_commit *, struct guest_apic *,
    unsigned vector, void *context, bool (*write)(void *, uint32_t, uint64_t));
/* Caller has checked NMI blocking and the empty VM-entry slot. A successful
 * write moves one coalesced pending NMI into this vCPU's reservation. New NMI
 * arrivals may then set apic.nmi_pending without replacing that reservation.
 * Failure retains pending and poisons the guard; do not enter or retry. */
bool vcpu_event_stage_nmi(struct vcpu_event_commit *, struct guest_apic *,
    void *context, bool (*write)(void *, uint32_t, uint64_t));
/* Serialized, pinned vCPU. The caller proves a real host-safe VM exit and
 * supplies its fields. This preserves the current conservative receipt gate;
 * vectoring recovery is not implemented. The clear callback must not mutate
 * the LAPIC or run the guest. Recursive commit poisons the transaction.
 *
 * A false return requires stop/quarantine, including a partial hardware clear.
 * Pending software state stays owned, but must NOT be injected again. Reset
 * this guard only when destroying/reinitializing the stopped vCPU domain.
 * Every receipt must match the reserved vector. Vector 2 releases only that reserved
 * event, preserving any later pending NMI. Nested forwarding is separate. */
bool vcpu_event_commit(struct vcpu_event_commit *, struct guest_apic *,
    unsigned vector, bool host_safe_exit, uint64_t reason, uint64_t vectoring,
    void *context, bool (*clear)(void *, uint32_t, uint64_t));
#ifdef __cplusplus
}
#endif
#endif
