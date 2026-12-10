#include "vmem_ad.hpp"

#include "../../../hv/firmware_accessed_cas.h"
#include "../../../hv/firmware_dirty_cas.h"
#include "../../../hv/firmware_dirty_transaction.h"
#include "../../../hv/firmware_memory.h"

namespace {

constexpr bool canonical(uint64_t x) noexcept {
    return (x >> 47) == 0 || (x >> 47) == 0x1ffffu;
}

constexpr bool shape(const fwd_plan *p) noexcept {
    return !(p->leaf_entry_gpa & 7u) && p->leaf_entry_gpa < FWM_RAM_SIZE && (p->leaf_value & 0xa7u) == 0xa3u &&
           !(p->leaf_value & UINT64_C(0xffffffff001fe000)) && canonical(p->rip) && canonical(p->next_rip) &&
           p->next_rip > p->rip && p->next_rip - p->rip <= 15 && (p->rflags & 2u) &&
           !(p->rflags & ~UINT64_C(0x250ed7));
}

}  // namespace

fwd_cas_result faa_atomic_cas(uint64_t *p, uint64_t expected, uint64_t desired) {
    return syle::vmem_cas_pte_bit<UINT64_C(0x20)>(p, expected, desired) ? FWD_CAS_OK : FWD_CAS_CONFLICT;
}

fwd_cas_result fwd_atomic_cas(uint64_t *p, uint64_t expected, uint64_t desired) {
    return syle::vmem_cas_pte_bit<UINT64_C(0x40)>(p, expected, desired) ? FWD_CAS_OK : FWD_CAS_CONFLICT;
}

bool fwd_apply(fwd_state *s, bool exclusive, bool c2, void *ctx, const fwd_ops *o) {
    if (!exclusive || !s || s->failed || s->consumed)
        return false;
    s->consumed = true;
    fwd_plan p{};
    if (!c2 || !o || !o->capture || !o->validate || !o->cas || !o->sample || !o->write || !o->capture(ctx, &p) ||
        !shape(&p) || !o->validate(ctx, &p, false) || !o->sample(ctx))
        goto fail;
    if (!(p.leaf_value & 0x40u)) {
        if (o->cas(ctx, p.leaf_entry_gpa, p.leaf_value, p.leaf_value | 0x40u) != FWD_CAS_OK)
            goto fail;
        s->dirty_changed = true;
    }
    if (!o->validate(ctx, &p, true) || !o->sample(ctx) ||
        ((p.rflags & 0x10000u) && !o->write(ctx, 0x6820, p.rflags & ~UINT64_C(0x10000))) ||
        !o->write(ctx, 0x681e, p.next_rip))
        goto fail;
    s->complete = true;
    return true;
fail:
    s->failed = true;
    return false;
}
