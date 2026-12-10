#include "../../../hv/firmware_timer_stage.h"
#include "../../../hv/firmware_timer_session.h"

namespace {

fts_result advance(fts_state *s, uint64_t domain, uint64_t now) {
    if (!s || !domain || s->domain != domain || now < s->timer.last_now)
        return FTS_INVALID;
    /* Never call the consuming base-model poll for an unowned IRQ. This also
     * blocks a same-time mask/zero-count write from erasing the event. */
    if (s->timer.armed && now >= s->timer.deadline && !(s->timer.lvt & (1u << 16)))
        return FTS_STOP_IRQ;
    uint8_t ignored = 0;
    lapic_timer_event e = lapic_timer_poll(&s->timer, now, &ignored);
    return e == LAPIC_TIMER_INVALID || e == LAPIC_TIMER_IRQ ? FTS_INVALID : FTS_OK;
}

} // namespace

bool fts_init(fts_state *s, uint64_t domain, uint64_t now) {
    if (!s || !domain)
        return false;
    lapic_timer_init_guest(&s->timer, now);
    s->domain = domain;
    return true;
}

fts_result fts_poll(fts_state *s, uint64_t domain, uint64_t now) {
    if (!s)
        return FTS_INVALID;
    fts_state next = *s;
    fts_result r = advance(&next, domain, now);
    if (r == FTS_OK)
        *s = next;
    return r;
}

fts_result fts_mmio(fts_state *s, uint64_t domain, uint64_t now, uint64_t off, unsigned width, bool write,
                    uint32_t *value) {
    if (!s || !value || width != 4)
        return FTS_INVALID;
    fts_state next = *s;
    uint32_t out = *value;
    fts_result r = advance(&next, domain, now);
    if (r != FTS_OK)
        return r;
    if (write && off == 0x320 && !next.timer.armed) {
        /* Register setup is not an interrupt. Permit low vector while idle,
         * but never start it or admit it on a running unmasked timer. */
        if (out & ~UINT32_C(0x300ff))
            return FTS_INVALID;
        next.timer.lvt = out;
    } else {
        bool unmasked = !(next.timer.lvt & (1u << 16));
        if (write && off == 0x380 && out && unmasked && (next.timer.lvt & 255) < 32)
            return FTS_STOP_VECTOR;
        if (write && off == 0x320 && next.timer.armed && !(out & (1u << 16)) && (out & 255) < 32)
            return FTS_STOP_VECTOR;
        if (!lapic_timer_mmio(&next.timer, off, width, write, &out, now))
            return FTS_INVALID;
    }
    *s = next;
    *value = out;
    return FTS_OK;
}

// --- Folded from firmware_timer_session.cpp ---
namespace {

fts_result admit(fts_session *s, uint64_t d, uint64_t now) {
    if (!s || !s->initialized)
        return FTS_INVALID;
    if (s->terminal)
        return s->reason;
    if (d != s->device.domain || now < s->observed_now) {
        s->terminal = true;
        s->reason = FTS_INVALID;
        return FTS_INVALID;
    }
    /* Track accepted clock observations even if the operation later rejects. */
    s->observed_now = now;
    if (s->device.timer.armed && now >= s->device.timer.deadline && !(s->device.timer.lvt & (1u << 16))) {
        s->terminal = true;
        s->reason = FTS_STOP_IRQ;
        return FTS_STOP_IRQ;
    }
    return FTS_OK;
}

fts_result finish(fts_session *s, fts_result r) {
    if (r == FTS_STOP_IRQ || r == FTS_STOP_VECTOR) {
        s->terminal = true;
        s->reason = r;
    }
    return r;
}

} // namespace

bool ftss_init(fts_session *s, uint64_t d, uint64_t now) {
    if (!s || s->initialized || s->terminal || !d)
        return false;
    if (!fts_init(&s->device, d, now))
        return false;
    s->observed_now = now;
    s->initialized = true;
    s->reason = FTS_OK;
    return true;
}

fts_result ftss_poll(fts_session *s, uint64_t d, uint64_t now) {
    fts_result r = admit(s, d, now);
    if (r != FTS_OK)
        return r;
    return finish(s, fts_poll(&s->device, d, now));
}

fts_result ftss_mmio(fts_session *s, uint64_t d, uint64_t now, uint64_t off, unsigned width, bool write, uint32_t *v) {
    fts_result r = admit(s, d, now);
    if (r != FTS_OK)
        return r;
    return finish(s, fts_mmio(&s->device, d, now, off, width, write, v));
}

void ftss_abort(fts_session *s) {
    if (s && !s->terminal) {
        s->terminal = true;
        s->reason = FTS_INVALID;
    }
}
