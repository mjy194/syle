#include "events.h"
extern "C" {
#include "../../../hv/guest_apic.h"
}
#include "../../hv/event_fields.h"

bool vcpu_event_stage_irq(struct vcpu_event_commit *commit, struct guest_apic *apic,
    unsigned vector, void *context, bool (*write)(void *, uint32_t, uint64_t)) {
    if (!commit) return false;
    uint8_t selected;
    if (commit->busy || commit->failed || commit->vector || !apic || !write ||
        vector < 32 || vector > 255 || !guest_apic_select(apic, &selected) ||
        selected != vector) {
        commit->failed = true;
        return false;
    }
    const uint32_t field = 0x4016;
    const uint64_t value = UINT32_C(0x80000000) | vector;
    if (!vmx_event_fields_write(&commit->failed, &commit->busy, context,
            write, &field, &value, 1)) return false;
    commit->vector = vector;
    return true;
}

bool vcpu_event_stage_nmi(struct vcpu_event_commit *commit, struct guest_apic *apic,
    void *context, bool (*write)(void *, uint32_t, uint64_t)) {
    if (!commit) return false;
    if (commit->busy || commit->failed || commit->vector || !apic ||
        !apic->nmi_pending || !write) {
        commit->failed = true;
        return false;
    }
    const uint32_t field = 0x4016;
    const uint64_t value = UINT32_C(0x80000202);
    if (!vmx_event_fields_write(&commit->failed, &commit->busy, context,
            write, &field, &value, 1)) return false;
    apic->nmi_pending = false;
    commit->vector = 2;
    return true;
}

bool vcpu_event_commit(struct vcpu_event_commit *commit, struct guest_apic *apic,
    unsigned vector, bool host_safe_exit, uint64_t reason, uint64_t vectoring,
    void *context, bool (*clear)(void *, uint32_t, uint64_t)) {
    if (!commit) return false;
    if (commit->busy || commit->failed || !apic || !clear || !host_safe_exit ||
        (reason >> 16) || (vectoring >> 32) || (vectoring & UINT64_C(0x80000000)) ||
        (vector != 2 && (vector < 32 || vector > 255)) ||
        vector != commit->vector) {
        commit->failed = true;
        return false;
    }
    struct guest_apic next = *apic;
    if (vector != 2 && !guest_apic_accept(&next, (uint8_t)vector)) {
        commit->failed = true;
        return false;
    }
    const uint32_t field = 0x4016;
    const uint64_t value = 0;
    if (!vmx_event_fields_write(&commit->failed, &commit->busy, context,
            clear, &field, &value, 1)) return false;
    *apic = next;
    commit->vector = 0;
    return true;
}
