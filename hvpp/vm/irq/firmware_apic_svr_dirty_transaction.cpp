#include "../../../hv/firmware_apic_svr_dirty_transaction.h"

fat_result fsdt_apply(fsdt_state *s, fct_state *a, uint64_t g[15], const fmm_memory *m, const fat_exit *e, uint32_t ecx,
                      uint32_t edx, bool exclusive, bool c2, void *ctx, bool (*sample)(void *),
                      fwd_cas_result (*cas)(void *, uint64_t *, uint64_t, uint64_t),
                      bool (*write)(void *, uint32_t, uint64_t)) {
    if (!exclusive || !s || !a)
        return FAT_REJECTED;
    if (s->failed) {
        a->failed = true;
        a->clock.timer.terminal = true;
        return FAT_FATAL;
    }
    if (s->consumed || a->failed || a->clock.timer.terminal || !c2 || !sample || !cas || !write)
        return FAT_REJECTED;
    if (!fsd_capture(m, e, g, a, ecx, edx, &s->plan))
        return FAT_REJECTED;
    s->consumed = true;
    if (!fsd_validate(&s->plan, false) || !sample(ctx))
        goto fail;
    if (fsd_compare_set(&s->plan, ctx, cas) != FWD_CAS_OK)
        goto fail;
    s->dirty_known = true;
    if (!fsd_validate(&s->plan, true) || !sample(ctx) || !fsd_validate(&s->plan, true) ||
        ((e->rflags & 0x10000u) && !write(ctx, 0x6820, e->rflags & ~UINT64_C(0x10000))) ||
        !write(ctx, 0x681e, s->plan.transaction.next_rip))
        goto fail;
    a->device.apic.irq.svr = s->plan.staged_device.apic.irq.svr;
    s->complete = true;
    return FAT_COMMITTED;
fail:
    s->failed = true;
    a->failed = true;
    a->clock.timer.terminal = true;
    return FAT_FATAL;
}
