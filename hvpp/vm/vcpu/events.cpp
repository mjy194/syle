#include "../../hv/abi/hw_field.h"
#include "events.h"

extern "C" {
    #include "guest_apic.h"
}
#include "../../hv/abi/event_fields.h"

bool vcpu_event_stage_irq(struct vcpu_event_commit *commit, struct guest_apic *apic, unsigned vector, void *context,
                          bool (*write)(void *, uint32_t, uint64_t)) {
    if (!commit)
        return false;
    uint8_t selected;
    if (commit->busy || commit->failed || commit->vector || !apic || !write || !vcpu_lapic_irq_vector_valid(vector) ||
        !guest_apic_select(apic, &selected) || selected != vector) {
        commit->failed = true;
        return false;
    }
    const uint32_t field = syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO);
    const uint64_t value = UINT32_C(0x80000000) | vector;
    if (!vmx_event_fields_write(&commit->failed, &commit->busy, context, write, &field, &value, 1))
        return false;
    commit->vector = vector;
    return true;
}

bool vcpu_event_stage_nmi(struct vcpu_event_commit *commit, struct guest_apic *apic, void *context,
                          bool (*write)(void *, uint32_t, uint64_t)) {
    if (!commit)
        return false;
    if (commit->busy || commit->failed || commit->vector || !apic || !apic->nmi_pending || !write) {
        commit->failed = true;
        return false;
    }
    const uint32_t field = syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO);
    const uint64_t value = UINT32_C(0x80000202);
    if (!vmx_event_fields_write(&commit->failed, &commit->busy, context, write, &field, &value, 1))
        return false;
    apic->nmi_pending = false;
    commit->vector = 2;
    return true;
}

bool vcpu_event_commit(struct vcpu_event_commit *commit, struct guest_apic *apic, unsigned vector, bool host_safe_exit,
                       uint64_t reason, uint64_t vectoring, void *context, bool (*clear)(void *, uint32_t, uint64_t)) {
    if (!commit)
        return false;
    if (commit->busy || commit->failed || !apic || !clear || !host_safe_exit || (reason >> 16) || (vectoring >> 32) ||
        (vectoring & UINT64_C(0x80000000)) || (vector != 2 && !vcpu_lapic_irq_vector_valid(vector)) ||
        vector != commit->vector) {
        commit->failed = true;
        return false;
    }
    struct guest_apic next = *apic;
    if (vector != 2 && !guest_apic_accept(&next, (uint8_t)vector)) {
        commit->failed = true;
        return false;
    }
    const uint32_t field = syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO);
    const uint64_t value = 0;
    if (!vmx_event_fields_write(&commit->failed, &commit->busy, context, clear, &field, &value, 1))
        return false;
    *apic = next;
    commit->vector = 0;
    return true;
}

bool vcpu_gp_stage(struct vcpu_gp_event *s, uint64_t flags, void *c, bool (*w)(void *, uint32_t, uint64_t)) {
    if (!s)
        return false;
    if (s->busy) {
        s->failed = true;
        return false;
    }
    if (s->failed || s->pending || !w)
        return false;
    const uint32_t fields[] = {syle_hw_field_id(SYLE_HW_GUEST_RFLAGS), syle_hw_field_id(SYLE_HW_ENTRY_ERROR_CODE), syle_hw_field_id(SYLE_HW_ENTRY_INSN_LEN), syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO)};
    const uint64_t values[] = {flags | 0x10000, 0, 0, 0x80000b0d};
    if (!vmx_event_fields_write(&s->failed, &s->busy, c, w, fields, values, 4))
        return false;
    s->pending = true;
    return true;
}

bool vcpu_gp_complete(struct vcpu_gp_event *s, bool proven, uint32_t vector, uint32_t interruption, void *c,
                      bool (*w)(void *, uint32_t, uint64_t)) {
    if (!s)
        return false;
    if (s->failed || s->busy || !s->pending || !w) {
        s->failed = true;
        return false;
    }
    if (!proven || ((vector | interruption) & 0x80000000u))
        return false;
    const uint32_t fields[] = {syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO), syle_hw_field_id(SYLE_HW_ENTRY_ERROR_CODE), syle_hw_field_id(SYLE_HW_ENTRY_INSN_LEN)};
    const uint64_t values[] = {0, 0, 0};
    if (!vmx_event_fields_write(&s->failed, &s->busy, c, w, fields, values, 3))
        return false;
    s->pending = false;
    return true;
}

bool vcpu_gp_entry(struct vcpu_gp_event *s, void *ctx, bool (*read)(void *, uint32_t, uint64_t *)) {
    if (!s)
        return false;
    if (s->busy) {
        s->failed = true;
        return false;
    }
    if (s->failed)
        return false;
    if (!s->pending)
        return true;
    if (!read)
        return false;
    const uint32_t fields[] = {syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO), syle_hw_field_id(SYLE_HW_ENTRY_ERROR_CODE), syle_hw_field_id(SYLE_HW_ENTRY_INSN_LEN)};
    const uint64_t values[] = {0x80000b0d, 0, 0};
    return vmx_event_fields_match(&s->failed, &s->busy, ctx, read, fields, values, 3);
}

bool vcpu_debug_pf_configure(struct vcpu_debug_pf *s, bool wanted, void *ctx,
                             bool (*read)(void *, uint32_t, uint64_t *), bool (*write)(void *, uint32_t, uint64_t)) {
    if (!s)
        return false;
    if (s->busy) {
        s->failed = true;
        return false;
    }
    if (s->failed)
        return false;
    if (s->armed == wanted)
        return true;
    if (!read || !write)
        return false;
    uint64_t bitmap;
    s->busy = true;
    if (!read(ctx, 0x4004, &bitmap) || s->failed || !s->busy) {
        s->busy = false;
        return false;
    }
    const uint32_t fields[] = {0x4006, 0x4008, 0x4004};
    const uint64_t values[] = {wanted ? UINT64_C(0x16) : UINT64_C(0), 0,
                               wanted ? (bitmap | 0x4000) : (bitmap & ~UINT64_C(0x4000))};
    for (unsigned i = 0; i < 3; i++) {
        if (!write(ctx, fields[i], values[i]) || s->failed || !s->busy) {
            s->failed = true;
            s->busy = false;
            return false;
        }
    }
    s->armed = wanted;
    s->busy = false;
    return true;
}

bool vcpu_debug_pf_stage(struct vcpu_debug_pf *s, uint64_t flags, uint32_t error, void *ctx,
                         bool (*write)(void *, uint32_t, uint64_t)) {
    if (!s)
        return false;
    if (s->busy) {
        s->failed = true;
        return false;
    }
    if (s->failed || s->pending || !write)
        return false;
    const uint32_t fields[] = {syle_hw_field_id(SYLE_HW_GUEST_RFLAGS), syle_hw_field_id(SYLE_HW_ENTRY_ERROR_CODE), syle_hw_field_id(SYLE_HW_ENTRY_INSN_LEN), syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO)};
    const uint64_t values[] = {flags | 0x10000, error, 0, 0x80000b0e};
    if (!vmx_event_fields_write(&s->failed, &s->busy, ctx, write, fields, values, 4))
        return false;
    s->error = error;
    s->pending = true;
    return true;
}

bool vcpu_debug_pf_complete(struct vcpu_debug_pf *s, bool proven, uint64_t vector, void *ctx,
                            bool (*write)(void *, uint32_t, uint64_t)) {
    if (!s)
        return false;
    if (s->failed || s->busy || !s->pending || !write) {
        s->failed = true;
        return false;
    }
    if (!proven || vector > UINT32_MAX || (vector & 0x80000000u))
        return false;
    const uint32_t fields[] = {syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO), syle_hw_field_id(SYLE_HW_ENTRY_ERROR_CODE)};
    const uint64_t values[] = {0, 0};
    if (!vmx_event_fields_write(&s->failed, &s->busy, ctx, write, fields, values, 2))
        return false;
    s->pending = false;
    return true;
}

bool vcpu_debug_pf_entry(struct vcpu_debug_pf *s, void *ctx, bool (*read)(void *, uint32_t, uint64_t *)) {
    if (!s)
        return false;
    if (s->busy) {
        s->failed = true;
        return false;
    }
    if (s->failed)
        return false;
    if (!s->pending)
        return true;
    if (!read)
        return false;
    const uint32_t fields[] = {syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO), syle_hw_field_id(SYLE_HW_ENTRY_ERROR_CODE), syle_hw_field_id(SYLE_HW_ENTRY_INSN_LEN)};
    const uint64_t values[] = {0x80000b0e, s->error, 0};
    return vmx_event_fields_match(&s->failed, &s->busy, ctx, read, fields, values, 3);
}
