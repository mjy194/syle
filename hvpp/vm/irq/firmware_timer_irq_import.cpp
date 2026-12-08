#include "../../../hv/firmware_timer_irq_import.h"

namespace {

bool fresh(const fti_owner *s) noexcept {
    return s && !s->domain && !s->origin && !s->last && !s->max_gap && !s->deadline_bus && !s->expirations &&
           !s->generation && !s->token && !s->reserved_expirations && !s->ready && !s->pending && !s->reserved &&
           !s->in_service && !s->terminal && !s->masked;
}

bool fail(fti_import_gate *g) noexcept {
    if (g)
        g->failed = true;
    return false;
}

}  // namespace

bool fti_import_once(fti_import_gate *g, fti_owner *out, const ft100 *s, uint64_t domain, uint64_t epoch,
                     uint64_t reference, bool quiet) {
    if (!g)
        return false;
    if (g->consumed || g->failed || g->source || g->domain || g->epoch)
        return fail(g);
    if (!quiet || !fresh(out) || !s || !domain || !epoch || s->epoch != epoch || !s->ready || s->terminal ||
        !s->armed || s->initial != 10000000 || s->divisor != 1 || s->lvt != 0x20020 || s->period_bus != FTI_PERIOD_BUS ||
        !s->max_gap || s->last < s->origin || s->last - s->origin > UINT64_MAX / 10 || !s->deadline_bus)
        return fail(g);
    /* The start timestamp need not equal origin; preserve any representable
     * absolute phase. A running unmasked source cannot have consumed a due
     * event, so its last successful sample must still precede the deadline. */
    if ((s->last - s->origin) * 10 >= s->deadline_bus)
        return fail(g);
    fti_owner n{};
    n.domain = domain;
    n.origin = s->origin;
    n.last = s->last;
    n.max_gap = s->max_gap;
    n.deadline_bus = s->deadline_bus;
    n.ready = true;
    if (!fti_sample(&n, domain, reference))
        return fail(g);
    *out = n;
    g->domain = domain;
    g->epoch = epoch;
    g->source = s;
    g->consumed = true;
    return true;
}
