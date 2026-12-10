#include "vtimer.hpp"
#include "../../../hv/firmware_timer_100m.h"
#include "../../../hv/firmware_timer_100m_mmio.h"
#include "../../../hv/firmware_timer_div2to1.h"
#include "../../../hv/firmware_timer_irq_owner.h"
#include "../../../hv/firmware_timer_irq_import.h"
#include "../../../hv/firmware_timer_irq_route.h"
#include "../../../hv/firmware_timer_irq_session_import.h"

namespace syle {

    void vtimer::set_now(uint64_t now_ns) noexcept {
        if (_failed)
            return;
        if (now_ns < _last_now_ns) {
            _failed = true;
            _armed = false;
            return;
        }
        _last_now_ns = now_ns;
    }

    void vtimer::arm_once(uint64_t dl_ns) noexcept {
        if (_failed)
            return;
        _periodic = false;
        _period_ns = 0;
        _deadline_ns = dl_ns;
        _armed = true;
    }

    void vtimer::arm_period(uint64_t per_ns) noexcept {
        if (_failed)
            return;
        if (!per_ns) {
            disarm();
            return;
        }
        if (per_ns > UINT64_MAX - _last_now_ns) {
            _failed = true;
            _armed = false;
            return;
        }
        _periodic = true;
        _period_ns = per_ns;
        _deadline_ns = _last_now_ns + per_ns;
        _armed = true;
    }

    void vtimer::disarm() noexcept {
        _armed = false;
        _periodic = false;
        _deadline_ns = 0;
        _period_ns = 0;
    }

    bool vtimer::poll(uint64_t now_ns, uint8_t &vec) noexcept {
        if (_failed || now_ns < _last_now_ns)
            return false;
        _last_now_ns = now_ns;
        if (!_armed || now_ns < _deadline_ns)
            return false;
        if (_periodic) {
            if (!advance_periodic(now_ns, _deadline_ns, _period_ns, _expirations)) {
                _failed = true;
                _armed = false;
                return false;
            }
        } else {
            _armed = false;
            _deadline_ns = 0;
            if (_expirations < UINT64_MAX)
                ++_expirations;
        }
        if (_masked || _vector < 16u)
            return false;
        vec = _vector;
        return true;
    }

    uint64_t vtimer::remaining_ns(uint64_t now_ns) const noexcept {
        if (_failed || !_armed || now_ns >= _deadline_ns)
            return 0;
        return _deadline_ns - now_ns;
    }

}  // namespace syle

// --- Folded from firmware_timer_100m.cpp ---
namespace {

constexpr bool valid_div(unsigned d) noexcept {
    return d && d <= 128 && !(d & (d - 1));
}

bool admit(ft100 *s, uint64_t e, uint64_t r) noexcept {
    if (!s || !s->ready || s->terminal)
        return false;
    if (e != s->epoch || r < s->last || r - s->last > s->max_gap || r < s->origin || r - s->origin > UINT64_MAX / 10) {
        s->terminal = true;
        return false;
    }
    return true;
}

}  // namespace

bool ft100_init(ft100 *s, uint64_t e, uint64_t r, uint64_t gap) {
    if (!s || s->ready || s->terminal || !e || !gap)
        return false;
    *s = ft100{};
    s->epoch = e;
    s->origin = r;
    s->last = r;
    s->max_gap = gap;
    s->lvt = 0x10000;
    s->divisor = 2;
    s->ready = true;
    return true;
}

ft100_result ft100_sample(ft100 *s, uint64_t e, uint64_t r, uint32_t *out) {
    if (!admit(s, e, r))
        return FT100_BAD;
    const uint64_t elapsed = (r - s->origin) * 10;
    /* Due event takes precedence over invalid optional-output use. */
    if (s->armed && elapsed >= s->deadline_bus && !(s->lvt & 0x10000u)) {
        s->terminal = true;
        return FT100_STOP;
    }
    ft100 n = *s;
    n.last = r;
    if (n.armed && elapsed >= n.deadline_bus) {
        if (n.lvt & 0x20000u) {
            uint64_t dummy_exp = 0;
            if (!syle::vtimer::advance_periodic(elapsed, n.deadline_bus, n.period_bus, dummy_exp)) {
                s->terminal = true;
                return FT100_BAD;
            }
        } else {
            n.armed = false;
        }
    }
    const uint64_t remain = n.armed ? n.deadline_bus - elapsed : 0;
    const uint64_t count = remain / n.divisor + (remain % n.divisor != 0 ? 1u : 0u);
    if (count > UINT32_MAX) {
        s->terminal = true;
        return FT100_BAD;
    }
    *s = n;
    if (out)
        *out = static_cast<uint32_t>(count);
    return FT100_OK;
}

ft100_result ft100_start(ft100 *s, uint64_t e, uint64_t r, uint32_t count, unsigned div, uint32_t lvt) {
    /* Observe any old event BEFORE cancellation/configuration. */
    const ft100_result rc = ft100_sample(s, e, r, nullptr);
    if (rc != FT100_OK)
        return rc;
    if (!valid_div(div) || (lvt & ~UINT32_C(0x300ff)))
        return FT100_BAD;
    const uint64_t bus = (r - s->origin) * 10;
    const uint64_t period = static_cast<uint64_t>(count) * div;
    if (period > UINT64_MAX - bus) {
        s->terminal = true;
        return FT100_BAD;
    }
    s->initial = count;
    s->divisor = div;
    s->lvt = lvt;
    s->period_bus = period;
    s->armed = count != 0;
    s->deadline_bus = count ? bus + period : 0;
    return FT100_OK;
}

bool ft100_entry_before(const ft100 *s, uint64_t latest) {
    if (!s || !s->ready || s->terminal || latest < s->last || latest - s->last > s->max_gap || latest < s->origin ||
        latest - s->origin > UINT64_MAX / 10)
        return false;
    return !s->armed || (latest - s->origin) * 10 < s->deadline_bus;
}

// --- Folded from firmware_timer_100m_mmio.cpp ---
namespace {

constexpr unsigned divisor(uint32_t dcr) noexcept {
    const unsigned n = (dcr & 3u) | ((dcr >> 1) & 4u);
    return n == 7 ? 1u : 2u << n;
}

}  // namespace

bool ft100_mmio_init(ft100_mmio *s, uint64_t epoch, uint64_t reference, uint64_t max_gap) {
    if (!s || s->dcr || !ft100_init(&s->timer, epoch, reference, max_gap))
        return false;
    s->dcr = 0;
    return true;
}

ft100_result ft100_mmio_access(ft100_mmio *s, uint64_t epoch, uint64_t reference, bool enabled, uint64_t offset,
                               unsigned width, bool write, uint32_t *value) {
    if (!s)
        return FT100_BAD;
    uint32_t current = 0;
    const ft100_result rc = ft100_sample(&s->timer, epoch, reference, &current);
    if (rc != FT100_OK)
        return rc;
    if (!enabled) {
        s->timer.terminal = true;
        return FT100_BAD;
    }
    if (!value || width != 4 || (offset != 0x320 && offset != 0x380 && offset != 0x390 && offset != 0x3e0))
        return FT100_BAD;
    if (!write) {
        const uint32_t result = offset == 0x320 ? s->timer.lvt
                                                : (offset == 0x380 ? s->timer.initial
                                                                   : (offset == 0x390 ? current : s->dcr));
        *value = result;
        return FT100_OK;
    }
    const uint32_t v = *value;
    if (offset == 0x390)
        return FT100_BAD;
    if (offset == 0x320) {
        if ((v & ~UINT32_C(0x300ff)) || (s->timer.armed && ((v ^ s->timer.lvt) & 0x20000u)))
            return FT100_BAD;
        s->timer.lvt = v;
        return FT100_OK;
    }
    if (offset == 0x3e0) {
        if ((v & ~UINT32_C(0xb)) || s->timer.armed)
            return FT100_BAD;
        s->dcr = v;
        s->timer.divisor = divisor(v);
        return FT100_OK;
    }
    return ft100_start(&s->timer, epoch, reference, v, s->timer.divisor, s->timer.lvt);
}

// --- Folded from firmware_timer_div2to1.cpp ---
ft100_result ft100_mmio_redivide_2_to_1(ft100_mmio *s, uint64_t epoch, uint64_t reference, bool enabled, unsigned width,
                                        uint32_t value) {
    if (!s)
        return FT100_BAD;
    const ft100_result r = ft100_sample(&s->timer, epoch, reference, nullptr);
    if (r != FT100_OK)
        return r;
    if (!enabled) {
        s->timer.terminal = true;
        return FT100_BAD;
    }
    ft100 *t = &s->timer;
    if (width != 4 || value != 0xb || s->dcr || t->divisor != 2 || !t->armed || t->initial != UINT32_MAX ||
        t->lvt != 0x30005 || t->period_bus != static_cast<uint64_t>(UINT32_MAX) * 2 || (t->deadline_bus & 1u))
        return FT100_BAD;
    /* sample has already admitted monotonic epoch/reference and elapsed*10. */
    const uint64_t elapsed = (reference - t->origin) * 10;
    if (t->deadline_bus <= elapsed)
        return FT100_BAD;
    const uint64_t remaining = t->deadline_bus - elapsed;
    if ((remaining & 1u) || remaining > t->period_bus)
        return FT100_BAD;
    const uint64_t next = remaining / 2;
    if (next > UINT64_MAX - elapsed) {
        t->terminal = true;
        return FT100_BAD;
    }
    t->deadline_bus = elapsed + next;
    t->period_bus = t->initial;
    t->divisor = 1;
    s->dcr = 0xb;
    return FT100_OK;
}

// --- Folded from firmware_timer_irq_owner.cpp ---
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
        if (!syle::vtimer::advance_periodic(elapsed, s->deadline_bus, FTI_PERIOD_BUS, s->expirations))
            return fail(s);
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

// --- Folded from firmware_timer_irq_import.cpp ---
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

// --- Folded from firmware_timer_irq_route.cpp ---
namespace {

bool fail(ftirt_route *r) noexcept {
    if (r) {
        r->failed = true;
        r->busy = false;
        fti_quarantine(r->owner);
    }
    return false;
}

bool live(ftirt_route *r) noexcept {
    if (!r || !r->ready || r->failed || r->busy || !r->source || !r->owner)
        return fail(r);
    return true;
}

constexpr bool same(const ft100 *a, const ft100 *b) noexcept {
    return a->epoch == b->epoch && a->origin == b->origin && a->last == b->last && a->deadline_bus == b->deadline_bus &&
           a->period_bus == b->period_bus && a->max_gap == b->max_gap && a->initial == b->initial && a->lvt == b->lvt &&
           a->divisor == b->divisor && a->ready == b->ready && a->armed == b->armed && a->terminal == b->terminal;
}

}  // namespace

bool ftirt_bind(ftirt_route *r, ft100 *s, fti_owner *owner, uint64_t d, uint64_t e) {
    if (!r || r->ready || r->failed || !s || !owner || !d || !e || !s->ready || s->terminal || s->epoch != e)
        return false;
    *r = ftirt_route{};
    r->source = s;
    r->owner = owner;
    r->domain = d;
    r->epoch = e;
    r->ready = true;
    return true;
}

bool ftirt_transfer(ftirt_route *r, uint64_t ref, bool safe) {
    if (!live(r))
        return false;
    if (r->retired)
        return fail(r);
    fti_import_gate g{};
    fti_owner o = *r->owner;
    const ft100 snapshot = *r->source;
    if (!fti_import_once(&g, &o, r->source, r->domain, r->epoch, ref, safe) || !same(r->source, &snapshot))
        return fail(r);
    /* No callbacks/intermediate externally visible publication. */
    r->retired_snapshot = snapshot;
    *r->owner = o;
    r->import = g;
    r->retired = true;
    return true;
}

bool ftirt_legacy_sample(ftirt_route *r, uint64_t ref, void *c, ftirt_legacy f) {
    if (!live(r))
        return false;
    if (r->retired || !f || r->source->epoch != r->epoch || r->source->terminal)
        return fail(r);
    r->busy = true;
    const ft100_result result = f(c, r->source, r->epoch, ref);
    if (r->failed || result != FT100_OK)
        return fail(r);
    r->busy = false;
    return true;
}

bool ftirt_sample(ftirt_route *r, uint64_t ref, void *c, ftirt_legacy f) {
    if (!live(r))
        return false;
    if (!r->retired)
        return ftirt_legacy_sample(r, ref, c, f);
    if (!same(r->source, &r->retired_snapshot) || !fti_sample(r->owner, r->domain, ref))
        return fail(r);
    return true;
}

// --- Folded from firmware_timer_irq_session_import.cpp ---
namespace {

bool owner_fresh(const fti_owner *s) noexcept {
    return !s->domain && !s->origin && !s->last && !s->max_gap && !s->deadline_bus && !s->expirations &&
           !s->generation && !s->token && !s->reserved_expirations && !s->ready && !s->pending && !s->reserved &&
           !s->in_service && !s->terminal && !s->masked;
}

bool session_fresh(const ftis_session *s) noexcept {
    return s && !s->ready && !s->failed && !s->busy && !s->domain && !s->vmcs && !s->attempts && !s->active_attempt &&
           owner_fresh(&s->owner) && s->event.phase == LEI_IDLE && !s->event.token && !s->event.vector &&
           !s->event.armed && !s->event.cancellable && !s->event.cleaned;
}

bool route_fresh(const ftirt_route *r) noexcept {
    return r && !r->source && !r->owner && !r->ready && !r->retired && !r->failed && !r->busy && !r->domain &&
           !r->epoch && !r->import.consumed && !r->import.failed && !r->import.domain && !r->import.epoch &&
           !r->import.source;
}

bool fail(ftis_session *s, ftirt_route *r) noexcept {
    if (s) {
        s->failed = true;
        fti_quarantine(&s->owner);
    }
    if (r)
        r->failed = true;
    return false;
}

}  // namespace

bool ftis_import(ftis_session *s, ftirt_route *r, ft100 *source, uint64_t domain, uint64_t vmcs, uint64_t epoch,
                 uint64_t reference, bool safe) {
    if (!session_fresh(s) || !route_fresh(r) || !vmcs || !safe)
        return fail(s, r);
    if (!ftirt_bind(r, source, &s->owner, domain, epoch) || !ftirt_transfer(r, reference, safe))
        return fail(s, r);
    /* This is the only persistent owner; session publication comes last. */
    s->domain = domain;
    s->vmcs = vmcs;
    s->ready = true;
    return true;
}
