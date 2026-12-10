#include "../../hv/firmware_irq_window.h"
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

// --- Folded from firmware_irq_window.cpp ---
namespace {

fiw_result fail(fiw_state *s) noexcept {
    if (s)
        s->failed = true;
    return FIW_FATAL;
}

bool identity(fiw_state *s, uint64_t d, uint64_t v) noexcept {
    return s && s->ready && !s->failed && !s->busy && d == s->domain && v == s->vmcs && d && v;
}

}  // namespace

bool fiw_init(fiw_state *s, uint64_t d, uint64_t v, uint32_t base, uint64_t caps) {
    if (!s || s->ready || s->failed || !d || !v || (base & 4u) || (caps & 4u) || !((caps >> 32) & 4u))
        return false;
    *s = fiw_state{};
    s->domain = d;
    s->vmcs = v;
    s->base = base;
    s->ready = true;
    return true;
}

fiw_result fiw_before(fiw_state *s, uint64_t d, uint64_t v, uint32_t actual, bool pending, bool priority,
                      const lei_snapshot *g, void *c, lei_write write, uint64_t *out) {
    if (!identity(s, d, v) || s->armed || !g || !write || !out || actual != s->base)
        return fail(s);
    const lei_irq idle{};
    const lei_gate gate = lei_check(&idle, 32, g);
    if (gate == LEI_REJECT)
        return fail(s);
    if (!pending || !priority)
        return FIW_WAIT;
    if (gate == LEI_READY)
        return FIW_READY;
    if (s->generation == UINT64_MAX)
        return fail(s);
    s->attempt = ++s->generation;
    s->busy = true;
    const bool ok = write(c, 0x4002, s->base | 4u);
    s->busy = false;
    if (!ok || s->failed)
        return fail(s);
    s->armed = true;
    *out = s->attempt;
    return FIW_ARMED;
}

fiw_result fiw_after(fiw_state *s, uint64_t d, uint64_t v, uint64_t attempt, uint32_t actual, uint32_t reason,
                     bool safe_exit, void *c, lei_write write) {
    if (!identity(s, d, v) || !s->armed || !attempt || attempt != s->attempt || actual != (s->base | 4u) ||
        !safe_exit || !write || (reason & ~UINT32_C(0xffff)))
        return fail(s);
    s->busy = true;
    const bool ok = write(c, 0x4002, s->base);
    s->busy = false;
    if (!ok || s->failed)
        return fail(s);
    s->armed = false;
    s->attempt = 0;
    return FIW_RECHECK;
}
