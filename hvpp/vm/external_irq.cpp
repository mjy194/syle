#include "external_irq.h"

void lei_init(lei_irq *s) {
    if (s)
        *s = lei_irq{};
}

lei_gate lei_check(const lei_irq *s, unsigned v, const lei_snapshot *g) {
    if (!s || !g || s->phase != LEI_IDLE || v < 32 || v > 255 || g->activity > 1 || g->entry_info || g->vectoring ||
        g->pf_pending || g->high_pending || g->blocking > 2 || (g->activity == 1 && g->blocking))
        return LEI_REJECT;
    return (!(g->rflags & (1ull << 9)) || (g->blocking & 3u)) ? LEI_DEFER_WINDOW : LEI_READY;
}

bool lei_stage(lei_irq *s, unsigned v, uint64_t token, const lei_snapshot *g, void *c, lei_write w) {
    if (!token || !w || lei_check(s, v, g) != LEI_READY)
        return false;
    *s = lei_irq{LEI_STAGED, token, static_cast<uint8_t>(v), false, true, false};
    /* Valid last. Any failed write forbids entry, including uncertain writes. */
    if (!w(c, 0x4018, 0) || !w(c, 0x401a, 0) || !w(c, 0x4016, 0x80000000u | v))
        return false;
    s->armed = true;
    s->cancellable = false;
    return true;
}

void lei_observe(lei_irq *s, bool vmfail, bool real_exit, uint32_t reason, uint32_t vectoring) {
    if (!s || s->phase != LEI_STAGED || !s->armed)
        return;
    if ((vmfail && !real_exit && !reason && !vectoring) ||
        (!vmfail && real_exit && (reason == 0x80000021u || reason == 0x80000022u) && !vectoring)) {
        s->armed = false;
        s->cancellable = true;
        return;
    }
    if (vmfail || !real_exit || vectoring || (reason & ~0xffffu)) {
        s->phase = LEI_QUARANTINED;
        return;
    }
    /* These intercepts require execution of a guest instruction after entry.
     * Never infer delivery from timer, EPT, exception, or entry-info valid. */
    switch (reason) {
        case 10:
        case 12:
        case 14:
        case 16:
        case 28:
        case 29:
        case 30:
        case 31:
        case 32:
        case 40:
            s->phase = LEI_DELIVERED;
            s->armed = false;
            return;
        default:
            s->phase = LEI_QUARANTINED;
            return;
    }
}

bool lei_cancel(lei_irq *s, void *c, lei_write w) {
    if (!s || !w || s->phase != LEI_STAGED || s->armed || !s->cancellable)
        return false;
    if (!w(c, 0x4016, 0) || !w(c, 0x4018, 0) || !w(c, 0x401a, 0))
        return false;
    lei_init(s);
    return true;
}

bool lei_clear_delivered(lei_irq *s, void *c, lei_write w) {
    if (!s || !w || s->phase != LEI_DELIVERED)
        return false;
    if (s->cleaned)
        return true;
    if (!w(c, 0x4016, 0) || !w(c, 0x4018, 0) || !w(c, 0x401a, 0))
        return false;
    s->cleaned = true;
    return true;
}

bool lei_account(lei_irq *s, void *c, lei_accept a) {
    if (!s || !a || s->phase != LEI_DELIVERED || !s->cleaned)
        return false;
    if (!a(c, s->token, s->vector))
        return false;
    lei_init(s);
    return true;
}
