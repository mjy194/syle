#include "../../../hv/firmware_pmtimer.h"

bool fpm_init_features(fpm_state *s, uint64_t e, uint64_t r, uint64_t gap, const fpm_features *f) {
    if (!s || s->ready || s->failed || !e || !gap || !f || f->s5_type > 7 ||
        ((f->timer_irq || f->s5) && !f->sci_control))
        return false;
    *s = fpm_state{};
    s->origin = r;
    s->last = r;
    s->epoch = e;
    s->max_gap = gap;
    s->pmba = 1;
    s->ready = true;
    s->features = *f;
    return true;
}

bool fpm_init(fpm_state *s, uint64_t e, uint64_t r, uint64_t gap) {
    const fpm_features features{};
    return fpm_init_features(s, e, r, gap, &features);
}

bool fpm_sample(fpm_state *s, uint64_t e, uint64_t r) {
    if (!s || !s->ready || s->failed)
        return false;
    if (e != s->epoch || r < s->last || r < s->origin || r - s->last > s->max_gap) {
        s->failed = true;
        return false;
    }
    const uint64_t elapsed = r - s->origin;
    /* Since 3579545<10000000, full result <= elapsed and cannot overflow. */
    const uint64_t ticks = (elapsed / 10000000) * UINT64_C(3579545) +
                           (elapsed % 10000000) * UINT64_C(3579545) / 10000000;
    if ((ticks >> 23) != (s->ticks >> 23))
        s->timer_status = true;
    s->ticks = ticks;
    s->last = r;
    return true;
}

bool fpm_config(fpm_state *s, unsigned off, unsigned width, bool write, uint32_t *v) {
    if (!s || !s->ready || s->failed || !v)
        return false;
    if (off == 0x40 && width == 4) {
        if (write) {
            if (*v != 1 && *v != 0xb001)
                return false;
            if (s->enable && *v != s->pmba)
                return false;
            s->pmba = *v;
        } else {
            *v = s->pmba;
        }
        return true;
    }
    if (off == 0x80 && width == 1) {
        if (write) {
            if (*v > 1 || (*v && s->pmba != 0xb001))
                return false;
            s->enable = static_cast<uint8_t>(*v);
        } else {
            *v = s->enable;
        }
        return true;
    }
    return false;
}

bool fpm_io(fpm_state *s, uint64_t e, uint64_t r, unsigned port, unsigned width, bool input, uint32_t *v) {
    if (!s || !s->ready || s->failed || !v || !s->enable || s->pmba != 0xb001)
        return false;
    if (s->features.timer_irq && port >= 0xb000 && port < 0xb004) {
        if ((width != 1 && width != 2) || (width == 2 && (port & 1u)) || !fpm_sample(s, e, r))
            return false;
        const bool status = port < 0xb002;
        if (input) {
            *v = (port & 1u) ? 0u : (status ? s->timer_status : s->timer_irq_enabled);
        } else if (!(port & 1u)) {
            if (status) {
                if (*v & 1u)
                    s->timer_status = false;
            } else {
                s->timer_irq_enabled = (*v & 1u) != 0;
            }
        }
        return true;
    }
    if (s->features.sci_control && port == 0xb004) {
        if (width != 2)
            return false;
        if (!input && s->features.s5 && (*v & 0x2000u) && ((*v >> 10) & 7u) == s->features.s5_type &&
            !(*v & ~0x3c01u)) {
            if (!fpm_sample(s, e, r))
                return false;
            s->sci_enabled = (*v & 1u) != 0;
            s->poweroff = true;
            return true;
        }
        if (!input && *v > 1)
            return false;
        if (!fpm_sample(s, e, r))
            return false;
        if (input)
            *v = s->sci_enabled ? 1u : 0u;
        else
            s->sci_enabled = *v != 0;
        return true;
    }
    if (port != 0xb008 || width != 4 || !input)
        return false;
    if (!fpm_sample(s, e, r))
        return false;
    *v = static_cast<uint32_t>(s->ticks) & 0xffffffu;
    return true;
}
