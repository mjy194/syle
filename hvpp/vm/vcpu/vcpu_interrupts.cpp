#include "vcpu.hpp"

extern "C" {
    #include "guest_apic.h"
}

namespace syle {
    namespace {
        bool commit_access(guest_apic &target, const guest_apic &next, const guest_apic_effect &event,
                           vcpu::irq_effect *effect) noexcept {
            if (event.eoi && event.level && !effect)
                return false;
            target = next;
            if (effect)
                *effect = {event.eoi, event.level, event.vector};
            return true;
        }
    }

    bool vcpu::interrupt_accessible() const noexcept {
        const auto s = load_state();
        return (s == exec_state::idle || s == exec_state::stopped) && _bank && !_bank->host_dirty;
    }

    bool vcpu::bind_interrupt_controller(guest_apic *apic) noexcept {
        if (!interrupt_accessible())
            return false;
        _apic = apic;
        return true;
    }

    bool vcpu::has_interrupt_controller() const noexcept {
        return _apic != nullptr;
    }

    bool vcpu::configure_interrupts(uint64_t now, bool x2apic, bool enabled) noexcept {
        if (!interrupt_accessible() || !_apic)
            return false;
        guest_apic next{};
        guest_apic_init_mode(&next, now, x2apic);
        if (enabled && !lapic_write(&next.irq, 0x80f, 0x1ff))
            return false;
        *_apic = next;
        return true;
    }

    bool vcpu::deliver_irq(uint8_t vector, bool level) noexcept {
        return interrupt_accessible() && _apic && guest_apic_enqueue(_apic, vector, level);
    }

    bool vcpu::service_interrupt_timer(uint64_t now) noexcept {
        return interrupt_accessible() && _apic && guest_apic_poll(_apic, now);
    }

    bool vcpu::poll_pending_irq(uint8_t *vector_out) const noexcept {
        return interrupt_accessible() && _apic && guest_apic_select(_apic, vector_out);
    }

    bool vcpu::acknowledge_irq(uint8_t vector) noexcept {
        return interrupt_accessible() && _apic && guest_apic_accept(_apic, vector);
    }

    bool vcpu::access_apic_mmio(uint32_t offset, unsigned width, bool write, uint64_t *value,
                                irq_effect *effect) noexcept {
        if (!interrupt_accessible() || !_apic || !value || (write && *value > UINT32_MAX))
            return false;
        auto next = *_apic;
        uint32_t data = write ? static_cast<uint32_t>(*value) : 0;
        guest_apic_effect event{};
        if (!guest_apic_mmio(&next, offset, width, write, &data, next.timer.last_now, &event) ||
            !commit_access(*_apic, next, event, effect))
            return false;
        if (!write)
            *value = data;
        return true;
    }

    bool vcpu::access_apic_msr(uint32_t msr, bool write, uint64_t *value, irq_effect *effect) noexcept {
        if (!interrupt_accessible() || !_apic || !value)
            return false;
        auto next = *_apic;
        guest_apic_effect event{};
        uint64_t data = 0;
        const bool ok = write ? guest_apic_write(&next, msr, *value, next.timer.last_now, &event) :
                                guest_apic_read(&next, msr, next.timer.last_now, &data);
        if (!ok || !commit_access(*_apic, next, event, effect))
            return false;
        if (!write)
            *value = data;
        return true;
    }
}
