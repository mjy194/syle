#include "ioapic.h"

namespace {

    constexpr uint32_t kMask = 1u << 16;
    constexpr uint32_t kLowActive = 1u << 13;
    constexpr uint32_t kLevel = 1u << 15;
    constexpr uint32_t kRemote = 1u << 14;

    bool deliver(ioapic *a, ioapic_pin *p) noexcept {
        if (!a->enqueue || !a->enqueue(a->context, static_cast<uint8_t>(p->low)))
            return false;
        if (p->low & kLevel)
            p->remote_irr = true;
        return true;
    }

    bool level_ready(const ioapic_pin *p) noexcept {
        return (p->low & kLevel) && !(p->low & kMask) && p->asserted && !p->remote_irr;
    }

}  // namespace

extern "C" {

void ioapic_init(struct ioapic *a, ioapic_enqueue_fn enqueue, void *context) {
    *a = ioapic{};
    a->enqueue = enqueue;
    a->context = context;
    for (unsigned i = 0; i < IOAPIC_PINS; ++i)
        a->pins[i].low = kMask;
}

void ioapic_init_guest(struct ioapic *a, ioapic_enqueue_fn enqueue, void *context) {
    ioapic_init(a, enqueue, context);
    a->guest_profile = true;
}

bool ioapic_set_level(struct ioapic *a, unsigned pin, bool high) {
    if (!a || pin >= IOAPIC_PINS)
        return false;
    const bool asserted = high != ((a->pins[pin].low & kLowActive) != 0);
    return ioapic_set_irq(a, pin, asserted);
}

bool ioapic_retry(struct ioapic *a, unsigned pin) {
    if (pin >= IOAPIC_PINS)
        return false;
    return !level_ready(&a->pins[pin]) || deliver(a, &a->pins[pin]);
}

bool ioapic_set_irq(struct ioapic *a, unsigned pin, bool asserted) {
    if (pin >= IOAPIC_PINS)
        return false;
    ioapic_pin *p = &a->pins[pin];
    const bool rising = asserted && !p->asserted;
    p->asserted = asserted;
    if (p->low & kLevel)
        return ioapic_retry(a, pin);
    if (rising && !(p->low & kMask))
        return deliver(a, p);
    return true;
}

bool ioapic_eoi(struct ioapic *a, uint8_t vector) {
    bool ok = true;
    for (unsigned i = 0; i < IOAPIC_PINS; ++i) {
        ioapic_pin *p = &a->pins[i];
        if (p->remote_irr && static_cast<uint8_t>(p->low) == vector) {
            p->remote_irr = false;
            if (!ioapic_retry(a, i))
                ok = false;
        }
    }
    return ok;
}

enum device_status ioapic_mmio(void *context, uint64_t offset, unsigned width, bool write, uint32_t *value) {
    auto *a = static_cast<ioapic *>(context);
    if (!a || !value || width != 4u || (offset & 3u))
        return DEVICE_FAULT;
    if (offset == 0u) {
        if (write) {
            if (*value > 255u)
                return DEVICE_FAULT;
            a->selector = static_cast<uint8_t>(*value);
        } else {
            *value = a->selector;
        }
        return DEVICE_HANDLED;
    }
    if (offset != 0x10u)
        return DEVICE_UNSUPPORTED;
    const unsigned reg = a->selector;
    if (reg < 3u) {
        if (write)
            return DEVICE_UNSUPPORTED;
        *value = (reg == 1u) ? 0x00170011u : 0u;
        return DEVICE_HANDLED;
    }
    if (reg < 0x10u || reg >= 0x10u + 2u * IOAPIC_PINS)
        return DEVICE_UNSUPPORTED;
    const unsigned pin = (reg - 0x10u) / 2u;
    ioapic_pin *p = &a->pins[pin];
    if (!write) {
        *value = (reg & 1u) ? 0u : (p->low | (p->remote_irr ? kRemote : 0u));
        return DEVICE_HANDLED;
    }
    if (p->remote_irr) {
        if (!a->guest_profile || (reg & 1u))
            return DEVICE_FAULT;
        const uint32_t low = *value & ~kRemote;
        if ((low & ~kMask) != (p->low & ~kMask))
            return DEVICE_FAULT;
        if (!(low & kMask)) {
            for (unsigned i = 0; i < IOAPIC_PINS; ++i) {
                if (i != pin && !(a->pins[i].low & kMask) &&
                    static_cast<uint8_t>(a->pins[i].low) == static_cast<uint8_t>(low))
                    return DEVICE_FAULT;
            }
        }
        p->low = low;
        return DEVICE_HANDLED;
    }
    if (reg & 1u)
        return (*value == 0u) ? DEVICE_HANDLED : DEVICE_FAULT;
    const uint32_t low = *value;
    if ((low & ~(0xffu | kMask | kLevel | (a->guest_profile ? kLowActive : 0u))) || (low & 0xffu) < 32u)
        return DEVICE_FAULT;
    if (!(low & kMask)) {
        for (unsigned i = 0; i < IOAPIC_PINS; ++i) {
            if (i != pin && !(a->pins[i].low & kMask) &&
                static_cast<uint8_t>(a->pins[i].low) == static_cast<uint8_t>(low))
                return DEVICE_FAULT;
        }
    }
    p->low = low;
    return ioapic_retry(a, pin) ? DEVICE_HANDLED : DEVICE_FAULT;
}

}  // extern "C"
