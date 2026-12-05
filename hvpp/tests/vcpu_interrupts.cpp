#include "../vm/vcpu/vcpu.hpp"
#include "../vm/vcpu/guest_apic.h"

#include <cassert>

int main() {
    lvs_state bank{}, other_bank{};
    bank.ready = other_bank.ready = true;
    guest_apic apic{}, other_apic{};
    syle::vcpu cpu{0, bank}, other{1, other_bank};
    uint8_t vector = 17;
    assert(!cpu.has_interrupt_controller() && !cpu.poll_pending_irq(&vector) && vector == 17);
    assert(cpu.bind_interrupt_controller(&apic) && other.bind_interrupt_controller(&other_apic));
    assert(cpu.has_interrupt_controller() && cpu.configure_interrupts(0, false));
    assert(other.configure_interrupts(0, true, true));
    assert(!cpu.deliver_irq(0x40));  // SVR software-disabled after reset.
    uint64_t value = 0x1ff;
    assert(cpu.access_apic_mmio(0xf0, 4, true, &value));
    assert(cpu.deliver_irq(0x41) && cpu.deliver_irq(0x52));
    assert(!cpu.acknowledge_irq(0x41));
    assert(cpu.poll_pending_irq(&vector) && vector == 0x52 && !other.poll_pending_irq(&vector));
    assert(cpu.acknowledge_irq(vector));
    assert(!cpu.poll_pending_irq(&vector));  // Lower priority cannot preempt in-service vector.
    value = 0;
    assert(cpu.access_apic_mmio(0xb0, 4, true, &value));
    assert(cpu.poll_pending_irq(&vector) && vector == 0x41);
    assert(!cpu.access_apic_msr(0x808, false, &value) && value == 0);
    assert(!cpu.access_apic_mmio(0x80, 8, false, &value) && value == 0);
    value = UINT64_C(1) << 32;
    assert(!cpu.access_apic_mmio(0x80, 4, true, &value) && value == (UINT64_C(1) << 32));

    assert(other.deliver_irq(0x60, true) && other.poll_pending_irq(&vector) && vector == 0x60);
    assert(other.acknowledge_irq(vector));
    value = 0;
    assert(!other.access_apic_msr(0x80b, true, &value));  // Must return level EOI to caller.
    syle::vcpu::irq_effect effect{};
    assert(other.access_apic_msr(0x80b, true, &value, &effect));
    assert(effect.eoi && effect.level && effect.vector == 0x60);
    assert(!other.access_apic_mmio(0xf0, 4, false, &value));
    value = 0x71;
    assert(other.access_apic_msr(0x832, true, &value));
    value = 1;
    assert(other.access_apic_msr(0x838, true, &value));
    assert(other.service_interrupt_timer(2048));
    assert(other.poll_pending_irq(&vector) && vector == 0x71);
    assert(!other.service_interrupt_timer(0));

    bank.host_dirty = true;
    assert(!cpu.bind_interrupt_controller(nullptr) && !cpu.deliver_irq(0x80));
    assert(!cpu.poll_pending_irq(&vector) && vector == 0x71);
    bank.host_dirty = false;
    cpu.request_stop();
    assert(cpu.stopped());
    assert(cpu.bind_interrupt_controller(nullptr) && !cpu.has_interrupt_controller());
    assert(cpu.bind_interrupt_controller(&apic));
    assert(cpu.close() && other.close());
    assert(!cpu.has_interrupt_controller() && !other.has_interrupt_controller());
    assert(!cpu.bind_interrupt_controller(&apic) && !cpu.deliver_irq(0x80));
}
