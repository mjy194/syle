#include "lapic_register.h"

namespace syle::vcpu {

    bool lapic_register_mmio(guest_apic *apic, uint32_t off, bool write, uint32_t *value, uint64_t now,
                             guest_apic_effect *effect) noexcept {
        if (!apic || !value)
            return false;
        if (write && !(apic->irq.svr & 0x100u) && (off == 0x2f0u || (off >= 0x320u && off <= 0x370u)))
            *value |= 1u << 16;
        if (write && off == 0xf0u) {
            if (*value & ~0x3ffu)
                return false;
            if (!(*value & 0x100u)) {
                for (unsigned i = 0; i < 6u; ++i)
                    apic->lvt[i] |= 1u << 16;
                apic->timer.lvt |= 1u << 16;
            }
            apic->irq.svr = *value | 15u;
        } else if (write && (off == 0x350u || off == 0x360u || off == 0x370u) &&
                   !(*value & ~(off == 0x370u ? 0x110ffu : 0x1f7ffu))) {
            // Delivery status and LINT remote IRR are read-only even on RMW writes.
            apic->lvt[off == 0x350u ? 3u : off == 0x360u ? 4u : 5u] = *value & ~0x5000u;
        } else if (write && (off == 0x330u || off == 0x340u || off == 0x2f0u)) {
            if (*value & ~0x117ffu)
                return false;
            apic->lvt[off == 0x2f0u ? 0u : off == 0x330u ? 1u : 2u] = *value & ~0x1000u;
        } else if (write && off == 0x3e0u && *value == apic->timer.divide) {
            // Re-selecting the current divisor preserves the running countdown.
        } else if (!guest_apic_mmio(apic, off, 4u, write, value, now, effect)) {
            return false;
        }
        return true;
    }

}  // namespace syle::vcpu

extern "C" bool syle_lapic_register_mmio(struct guest_apic *apic, uint32_t off, bool write, uint32_t *value,
                                         uint64_t now, struct guest_apic_effect *effect) {
    return syle::vcpu::lapic_register_mmio(apic, off, write, value, now, effect);
}
