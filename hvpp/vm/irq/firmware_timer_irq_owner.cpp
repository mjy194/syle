#include "../../../hv/firmware_timer_irq_owner.h"

namespace {

bool live(const fti_owner *s) noexcept {
    return s && s->ready && !s->terminal;
}

bool fail(fti_owner *s) noexcept {
    if (s)
        s->terminal = true;
    return false;
}

bool owned(fti_owner *s, uint64_t t, bool proof) noexcept {
    if (!live(s))
        return false;
    if (!proof || !s->reserved || !t || t != s->token || !s->pending || s->in_service)
        return fail(s);
    return true;
}

}  // namespace

bool fti_init(fti_owner *s, uint64_t d, uint64_t r, uint64_t gap) {
    if (!s || s->ready || s->terminal || !d || !gap)
        return false;
    *s = fti_owner{};
    s->domain = d;
    s->origin = r;
    s->last = r;
    s->max_gap = gap;
    s->deadline_bus = FTI_PERIOD_BUS;
    s->ready = true;
    return true;
}

bool fti_sample(fti_owner *s, uint64_t d, uint64_t r) {
    if (!live(s))
        return false;
    if (d != s->domain || r < s->last || r - s->last > s->max_gap || r < s->origin || r - s->origin > UINT64_MAX / 10)
        return fail(s);
    const uint64_t elapsed = (r - s->origin) * 10;
    if (elapsed >= s->deadline_bus) {
        const uint64_t k = (elapsed - s->deadline_bus) / FTI_PERIOD_BUS + 1;
        if (k > (UINT64_MAX - s->deadline_bus) / FTI_PERIOD_BUS || k > UINT64_MAX - s->expirations)
            return fail(s);
        s->deadline_bus += k * FTI_PERIOD_BUS;
        s->expirations += k;
        if (!s->masked)
            s->pending = true;
    }
    s->last = r;
    return true;
}

bool fti_reserve(fti_owner *s, uint64_t *t, uint8_t *v) {
    if (!live(s) || !t || !v || !s->pending || s->reserved || s->in_service)
        return false;
    if (s->generation == UINT64_MAX)
        return fail(s);
    s->token = ++s->generation;
    s->reserved_expirations = s->expirations;
    s->reserved = true;
    *t = s->token;
    *v = FTI_VECTOR;
    return true;
}

bool fti_cancel(fti_owner *s, uint64_t t, bool clean) {
    if (!owned(s, t, clean))
        return false;
    s->reserved = false;
    s->token = 0;
    s->reserved_expirations = 0;
    return true;
}

bool fti_account(fti_owner *s, uint64_t t, bool clean) {
    if (!owned(s, t, clean))
        return false;
    s->pending = !s->masked && s->expirations > s->reserved_expirations;
    s->in_service = true;
    s->reserved = false;
    s->token = 0;
    s->reserved_expirations = 0;
    return true;
}

bool fti_eoi(fti_owner *s) {
    if (!live(s))
        return false;
    if (s->reserved)
        return fail(s);
    s->in_service = false;
    return true;
}

bool fti_mask(fti_owner *s, bool masked) {
    if (!live(s))
        return false;
    if (s->reserved)
        return fail(s);
    s->masked = masked;
    return true;
}

void fti_quarantine(fti_owner *s) {
    (void)fail(s);
}
