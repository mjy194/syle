#include "../../../hv/firmware_vars_dirty_transaction.h"

namespace {

bool capture(void *x, fwd_plan *out) noexcept {
    auto *s = static_cast<fvdt_state *>(x);
    if (!fvd_validate(&s->plan, false))
        return false;
    *out = s->plan.transaction;
    return true;
}

constexpr bool bind_plan(const fwd_plan *a, const fwd_plan *b) noexcept {
    return a->leaf_entry_gpa == b->leaf_entry_gpa && a->leaf_value == b->leaf_value && a->rip == b->rip &&
           a->next_rip == b->next_rip && a->rflags == b->rflags;
}

bool validate(void *x, const fwd_plan *p, bool after) noexcept {
    auto *s = static_cast<fvdt_state *>(x);
    return bind_plan(p, &s->plan.transaction) && fvd_validate(&s->plan, after);
}

fwd_cas_result compare(void *x, uint64_t address, uint64_t old_val, uint64_t desired) noexcept {
    auto *s = static_cast<fvdt_state *>(x);
    if (address != s->plan.transaction.leaf_entry_gpa || old_val != s->plan.transaction.leaf_value ||
        desired != (old_val | 0x40u))
        return FWD_CAS_CONFLICT;
    return fvd_compare_set(&s->plan, s->callback_context, s->cas);
}

bool sample(void *x) noexcept {
    auto *s = static_cast<fvdt_state *>(x);
    return s->sample(s->callback_context);
}

bool write_vm(void *x, uint32_t field, uint64_t value) noexcept {
    auto *s = static_cast<fvdt_state *>(x);
    return s->write(s->callback_context, field, value);
}

}  // namespace

fat_result fvdt_apply(fvdt_state *s, fvr_state *vars, uint64_t g[15], const fmm_memory *m, const fat_exit *e,
                      bool exclusive, bool c2, void *ctx, bool (*sample_fn)(void *),
                      fwd_cas_result (*cas_fn)(void *, uint64_t *, uint64_t, uint64_t),
                      bool (*write_fn)(void *, uint32_t, uint64_t)) {
    if (!exclusive || !s || !vars)
        return FAT_REJECTED;
    if (s->transaction.failed) {
        vars->failed = true;
        return FAT_FATAL;
    }
    if (s->transaction.consumed || vars->failed || !c2 || !sample_fn || !cas_fn || !write_fn)
        return FAT_REJECTED;
    if (!fvd_capture(m, e, g, vars, &s->plan) || (s->plan.transaction.leaf_value & 0x40u))
        return FAT_REJECTED;
    s->staged = *vars;
    if (!fvr_probe(&s->staged, m->memory, vars->address, 1, vars->stage ? 0x70u : 0x50u))
        return FAT_REJECTED;
    s->callback_context = ctx;
    s->sample = sample_fn;
    s->cas = cas_fn;
    s->write = write_fn;
    const fwd_ops ops{capture, validate, compare, sample, write_vm};
    if (!fwd_apply(&s->transaction, true, true, s, &ops)) {
        vars->failed = true;
        return FAT_FATAL;
    }
    *vars = s->staged;
    return FAT_COMMITTED;
}
