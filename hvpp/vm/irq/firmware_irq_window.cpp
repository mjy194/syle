#include "../../../hv/firmware_irq_window.h"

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
