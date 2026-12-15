#include "masked.h"

namespace {

    bool masked(const struct lpic_state *s) noexcept {
        return s->slave == 255 && (s->master == 255 || s->master == 251);
    }

    bool valid(const struct lpic_state *s) noexcept {
        if (!s || s->failed)
            return false;
        for (unsigned i = 0; i < 2; i++) {
            const struct lpic_chip *c = &s->chip[i];
            const uint8_t mask = i ? s->slave : s->master;
            if ((!mask && !c->started) || (c->phase == 1 && (c->vector || c->cascade || c->aeoi)) ||
                (c->phase == 2 && (c->cascade || c->aeoi)) || (c->phase == 3 && c->aeoi) || c->phase > 3 ||
                (!c->started && (c->phase || c->vector || c->cascade || c->aeoi)))
                return false;
            if (c->started) {
                if (c->phase && mask)
                    return false;
                if (c->phase != 1 && (c->vector < 32 || (c->vector & 7)))
                    return false;
                if ((c->phase == 3 || !c->phase) && c->cascade != (i ? 2 : 4))
                    return false;
            }
        }
        /* Only ICW-induced zero masks may temporarily violate the cold mask profile. */
        if (!masked(s) && !((s->master == 0 && s->chip[0].started) || (s->slave == 0 && s->chip[1].started)))
            return false;
        return (s->master == 0 || s->master == 255 || s->master == 251) && (s->slave == 0 || s->slave == 255);
    }

}  // namespace

bool lpic_entry_ok(const struct lpic_state *s, uint64_t flags) {
    return valid(s) && (!(s->chip[0].phase || s->chip[1].phase || !masked(s)) || !(flags & (1u << 9)));
}

void lpic_init(struct lpic_state *s) {
    if (s) {
        *s = lpic_state{};
        s->master = 255;
        s->slave = 255;
    }
}

bool lpic_access(struct lpic_state *s, unsigned port, bool write, uint8_t *byte, uint64_t flags) {
    if (!s || s->failed)
        return false;
    const bool input = !write;
    if (!byte || !lpic_entry_ok(s, flags) || (port != 0x20 && port != 0x21 && port != 0xa0 && port != 0xa1)) {
        s->failed = true;
        return false;
    }
    struct lpic_state next = *s;
    const unsigned n = port >= 0xa0;
    struct lpic_chip *c = &next.chip[n];
    uint8_t *mask = n ? &next.slave : &next.master;
    uint8_t value = *mask;
    if (!(port & 1)) {
        /* No OCW/IRR/ISR/EOI fake completion. Only exact cascaded edge ICW1. */
        if (input || static_cast<uint8_t>(*byte) != 0x11 || (flags & (1u << 9))) {
            s->failed = true;
            return false;
        }
        *c = lpic_chip{};
        c->phase = 1;
        c->started = true;
        *mask = 0;
    } else if (!input) {
        value = static_cast<uint8_t>(*byte);
        if (c->phase == 1) {
            if (value < 32 || (value & 7)) {
                s->failed = true;
                return false;
            }
            c->vector = value;
            c->phase = 2;
        } else if (c->phase == 2) {
            if (value != (n ? 2 : 4)) {
                s->failed = true;
                return false;
            }
            c->cascade = value;
            c->phase = 3;
        } else if (c->phase == 3) {
            if (value != 1 && value != 3) {
                s->failed = true;
                return false;
            }
            c->aeoi = value == 3;
            c->phase = 0;
        } else {
            *mask = value;
            /* Slave stays masked; cascade may open only after slave restoration. */
            if (n ? value != 255 : (value != 255 && (value != 251 || next.slave != 255))) {
                s->failed = true;
                return false;
            }
        }
    }
    if (!lpic_entry_ok(&next, flags)) {
        s->failed = true;
        return false;
    }
    *s = next;
    if (input)
        *byte = value;
    return true;
}
