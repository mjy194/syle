#ifndef SYLE_NESTED_LAPIC_TRANSFER_H
#define SYLE_NESTED_LAPIC_TRANSFER_H
#include "../../../../hvpp/vm/vcpu/guest_apic.h"

/* Transfer a selected L1 LAPIC event to the current VMCS02 entry slot. Caller
 * has checked L1 pin controls, L2 blocking and the empty slot. All accesses
 * are serialized; the writer must not mutate the LAPIC or reenter execution.
 * A successful write transfers event ownership to VMCS02, not proof of L2
 * delivery. The caller must retain/forward its entry and vectoring state until
 * delivery or teardown. Any failure requires stopping the nested domain;
 * even a failed write can have partially changed hardware. */
bool nested_lapic_transfer(struct guest_apic *, uint64_t event,
    void *context, bool (*write)(void *, uint32_t, uint64_t));
#endif
