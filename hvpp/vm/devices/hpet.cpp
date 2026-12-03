#include "hpet.h"

void hpet_init(struct hpet_device *s, bool timer0_irq) {
    *s = {};
    s->timer0_irq = timer0_irq;
}

bool hpet_poll(struct hpet_device *s, uint64_t now, bool *edge) {
    *edge = false;
    if (!s->enabled)
        return true;
    if (now < s->started)
        return false;
    if (s->timer0_irq)
        *edge = hpet_irq_poll(&s->irq, s->count + now - s->started);
    return true;
}

bool hpet_poll_deliver(struct hpet_device *s, struct hpet_delivery *delivery, uint64_t now, void *context,
                       bool (*pulse)(void *)) {
    if (!delivery)
        return false;
    if (delivery->busy || delivery->failed || delivery->pending || !s || !pulse) {
        delivery->failed = true;
        return false;
    }
    delivery->busy = true;
    bool edge = false;
    bool ok = hpet_poll(s, now, &edge);
    if (ok && edge) {
        delivery->pending = true;
        ok = pulse(context);
    }
    delivery->busy = false;
    if (!ok || delivery->failed) {
        delivery->failed = true;
        return false;
    }
    delivery->pending = false;
    return true;
}

bool hpet_access(struct hpet_device *s, uint64_t now, unsigned off, unsigned width, bool write, uint64_t *value) {
    if ((width != 4 && width != 8) || (off & (width - 1)) || off > 4096 - width)
        return false;
    uint64_t count = s->count;
    if (s->enabled)
        count += now - s->started;
    uint64_t v = *value;
    switch (off) {
        case 0:
            if (write)
                return false;
            v = 0x80860201;
            if (width == 8)
                v |= UINT64_C(100000000) << 32;
            break;
        case 4:
            if (write)
                return false;
            v = 100000000;
            break; /* femtoseconds per tick */
        case 0x10:
            if (write) {
                if (v & ~UINT64_C(1))
                    return false;
                s->count = count;
                s->started = now;
                s->enabled = v & 1;
            } else
                v = s->enabled;
            break;
        case 0xf0:
            if (write) {
                if (s->enabled)
                    return false;
                s->count = (uint32_t)v;
                if (s->timer0_irq && s->irq.armed)
                    s->irq.deadline = hpet_next_match((uint32_t)v, s->irq.target);
            } else
                v = (uint32_t)count;
            break;
        case 0x100:
            if (s->timer0_irq) {
                if (write)
                    hpet_irq_set_config(&s->irq, (uint32_t)v);
                else
                    v = hpet_irq_config(&s->irq) | (width == 8 ? UINT64_C(8) << 32 : 0);
            } else {
                if (write && v)
                    return false;
                v = 0;
            }
            break;
        case 0x104:
            if (s->timer0_irq)
                v = 8;
            else {
                if (write && v)
                    return false;
                v = 0;
            }
            break;
        case 0x108:
            if (s->timer0_irq) {
                if (write)
                    hpet_irq_set_match(&s->irq, count, (uint32_t)v);
                else
                    v = s->irq.target;
                break;
            }
            /* fall through */
        case 0x128:
        case 0x148:
            if (write)
                s->compare[(off - 0x108) / 32] = v;
            else
                v = s->compare[(off - 0x108) / 32];
            break;
        case 0x14:
        case 0x20:
        case 0x24:
        case 0xf4:
        case 0x120:
        case 0x140:
        case 0x124:
        case 0x144:
        case 0x10c:
        case 0x12c:
        case 0x14c:
            if (write && v)
                return false;
            v = 0;
            break;
        default:
            return false;
    }
    if (!write)
        *value = width == 4 ? (uint32_t)v : v;
    return true;
}

bool hpet_access_commit(struct hpet_device *s, struct hpet_access_guard *guard, uint64_t now, unsigned offset,
                        unsigned width, bool write, uint64_t value, void *context, bool (*commit)(void *, uint64_t)) {
    if (!guard)
        return false;
    if (guard->busy || guard->failed || !s || !commit) {
        guard->failed = true;
        return false;
    }
    guard->busy = true;
    struct hpet_device next = *s;
    bool ok = hpet_access(&next, now, offset, width, write, &value);
    if (ok)
        ok = commit(context, value);
    guard->busy = false;
    if (!ok || guard->failed) {
        guard->failed = true;
        return false;
    }
    *s = next;
    return true;
}
