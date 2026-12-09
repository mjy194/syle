#include <cassert>
#include <cstdint>

#include "../vm/irq/virq.hpp"
#include "../vm/irq/vlapic.hpp"
#include "../vm/irq/vtimer.hpp"
#include "../vm/vm.hpp"

using namespace syle;

static void test_vlapic() {
    vlapic apic;
    apic.reset(3u, true);

    uint64_t v = 0;
    assert(apic.rd(vlapic::reg_id, v) && v == (UINT64_C(3) << 24));
    assert(apic.rd(vlapic::reg_ver, v) && v == UINT64_C(0x00050014));
    assert(apic.rd(vlapic::reg_svr, v) && v == UINT64_C(0x1ff));
    assert(apic.rd(vlapic::reg_dfr, v) && v == UINT32_MAX);
    assert(apic.rd(vlapic::reg_tpr, v) && v == 0u);
    assert(apic.rd(vlapic::reg_ppr, v) && v == 0u);

    // Reject unaligned / unknown / out-of-range writes atomically.
    assert(!apic.rd(0x024u, v));
    assert(!apic.rd(0x3f0u, v));
    assert(!apic.wr(vlapic::reg_tpr, 0x100u));
    assert(!apic.wr(vlapic::reg_tpr, UINT64_C(1) << 32));
    assert(!apic.wr(vlapic::reg_eoi, 1u));
    assert(!apic.wr(vlapic::reg_svr, 0x200u));
    assert(!apic.wr(vlapic::reg_lvt_timer, 0x40000u));
    assert(!apic.wr(vlapic::reg_timer_dcr, 0x4u));
    assert(!apic.wr(vlapic::reg_ppr, 0u));

    // Reject low vectors and invalid modes.
    assert(!apic.can_inject(15u, vlapic::mode_fixed_edge));
    assert(!apic.inject(15u, vlapic::mode_fixed_edge));
    assert(!apic.can_inject(0x40u, 7u));
    assert(!apic.inject(0x40u, 7u));

    // Priority arbitration: inject 0x31 and 0x52; 0x52 pops first.
    assert(apic.inject(0x31u, vlapic::mode_fixed_edge));
    assert(apic.inject(0x52u, vlapic::mode_fixed_level));
    assert(!apic.can_inject(0x52u, vlapic::mode_fixed_edge));
    assert(!apic.inject(0x52u, vlapic::mode_fixed_edge));
    assert(apic.can_inject(0x52u, vlapic::mode_fixed_level));
    assert(apic.inject(0x52u, vlapic::mode_fixed_level));

    // TPR class 5 blocks 0x52 (class 5 <= 5).
    assert(apic.wr(vlapic::reg_tpr, 0x50u));
    uint8_t vec = 0;
    assert(!apic.pop_irq(vec));
    assert(apic.wr(vlapic::reg_tpr, 0x40u));
    assert(apic.pop_irq(vec) && vec == 0x52u);

    // While 0x52 is in service, PPR is 0x50, so 0x31 cannot preempt.
    assert(apic.rd(vlapic::reg_ppr, v) && v == 0x50u);
    assert(!apic.pop_irq(vec));

    // Higher class 0x60 can preempt 0x52.
    assert(apic.inject(0x60u, vlapic::mode_fixed_edge));
    assert(apic.pop_irq(vec) && vec == 0x60u);
    assert(apic.rd(vlapic::reg_ppr, v) && v == 0x60u);

    // EOI retires 0x60 (edge), then EOI retires 0x52 (level).
    bool level = true;
    assert(apic.eoi_vec(vec, level) && vec == 0x60u && !level);
    assert(apic.rd(vlapic::reg_ppr, v) && v == 0x50u);
    assert(apic.wr(vlapic::reg_eoi, 0u));
    assert(apic.last_eoi_valid() && apic.last_eoi_vec() == 0x52u && apic.last_eoi_level());

    // Lower TPR to 0x20 so 0x31 becomes deliverable.
    assert(apic.wr(vlapic::reg_tpr, 0x20u));
    assert(apic.pop_irq(vec) && vec == 0x31u);
    apic.eoi();
    assert(!apic.pop_irq(vec));

    // NMI delivery is independent of software APIC enable.
    assert(apic.wr(vlapic::reg_svr, 0x0ffu));
    assert(!apic.sw_enabled());
    assert(!apic.can_inject(0x40u, vlapic::mode_fixed_edge));
    assert(!apic.inject(0x40u, vlapic::mode_fixed_edge));
    assert(apic.inject(2u, vlapic::mode_nmi));
    assert(apic.nmi_pending() && apic.pop_nmi() && !apic.nmi_pending());
}

static void test_vtimer() {
    vtimer t;
    t.reset(1000u);
    t.set_vec(0x40u);
    t.set_masked(false);

    // One-shot mode.
    t.arm_once(2500u);
    uint8_t vec = 0;
    assert(t.armed() && !t.periodic());
    assert(t.remaining_ns(1500u) == 1000u);
    assert(!t.poll(2499u, vec));
    assert(!t.poll(2000u, vec));
    assert(t.last_now_ns() == 2499u);
    assert(t.poll(2500u, vec) && vec == 0x40u);
    assert(!t.armed() && t.expirations() == 1u);
    assert(!t.poll(3000u, vec));

    // Periodic mode with multi-period coalescing.
    t.arm_period(500u);
    assert(t.armed() && t.periodic() && t.deadline_ns() == 3500u);
    assert(!t.poll(3499u, vec));
    vec = 0;
    assert(t.poll(4600u, vec) && vec == 0x40u);
    assert(t.armed() && t.deadline_ns() == 5000u && t.expirations() == 4u);

    // Masked expiry consumes phase without delivering IRQ.
    t.set_masked(true);
    vec = 0;
    assert(!t.poll(5200u, vec) && vec == 0u);
    assert(t.deadline_ns() == 5500u && t.expirations() == 5u);

    // Disarm stops further expiries.
    t.set_masked(false);
    t.disarm();
    assert(!t.armed() && !t.poll(9000u, vec));

    // Overflow fails closed.
    uint64_t dl = UINT64_MAX - 10u;
    uint64_t exp = 0u;
    assert(!vtimer::advance_periodic(UINT64_MAX, dl, 100u, exp));
    assert(dl == UINT64_MAX - 10u && exp == 0u);
}

static void test_virq_sparse_lifecycle_and_vm() {
    static vm test_vm;
    auto &ic = test_vm.irq();
    ic.reset();
    assert(ic.cpu_count() == 0u);
    assert(!ic.has_cpu(0u) && ic.lapic(0u) == nullptr && ic.timer(0u) == nullptr);

    // Sparse bind: admit CPU 0 and CPU 2, leaving CPU 1 unbound.
    ic.admit_cpu(0u);
    ic.admit_cpu(2u);
    assert(ic.cpu_count() == 2u);
    assert(ic.has_cpu(0u) && !ic.has_cpu(1u) && ic.has_cpu(2u));
    assert(ic.lapic(1u) == nullptr && ic.timer(1u) == nullptr);

    // Unbound middle CPU 1 is rejected for GSI, unicast IPI, and source IPI.
    assert(!ic.configure_gsi(1u, 0x31u, 1u, false, false));
    assert(!ic.send_ipi(0u, {1u, 0x55u, vlapic::mode_fixed_edge, false}));
    assert(!ic.send_ipi(1u, {0u, 0x55u, vlapic::mode_fixed_edge, false}));

    // Broadcast from CPU 0 delivers only to bound peer CPU 2 (skips unbound CPU 1).
    uint8_t vec = 0;
    assert(ic.send_ipi(0u, {0u, 0x58u, vlapic::mode_fixed_edge, true}));
    assert(!ic.next_irq(0u, vec));
    assert(!ic.next_irq(1u, vec));
    assert(ic.next_irq(2u, vec) && vec == 0x58u);
    ic.eoi(2u);

    // Configure level GSI 11 -> CPU 2, arm timer + inject pending IRQ on CPU 2, then close/remove CPU 2.
    assert(ic.configure_gsi(11u, 0x44u, 2u, true, false));
    ic.set_gsi(11u, true);
    assert(ic.gsi(11u)->remote_irr);
    assert(ic.lapic(2u)->inject(0x66u, vlapic::mode_fixed_edge));
    ic.timer(2u)->set_vec(0x71u);
    ic.timer(2u)->set_masked(false);
    ic.timer(2u)->arm_once(500u);

    // Close CPU 2: membership removed, stale Remote-IRR cleared, GSI masked, broadcast has no peers.
    ic.remove_cpu(2u);
    assert(!ic.has_cpu(2u) && ic.cpu_count() == 1u);
    assert(ic.lapic(2u) == nullptr && ic.timer(2u) == nullptr);
    assert(!ic.gsi(11u)->remote_irr && ic.gsi(11u)->masked);
    assert(!ic.next_irq(2u, vec));
    assert(!ic.send_ipi(0u, {0u, 0x59u, vlapic::mode_fixed_edge, true}));

    // clear_state() wipes guest LAPIC/timer/GSI state while preserving sparse membership.
    assert(ic.configure_gsi(4u, 0x64u, 0u, true, false));
    ic.set_gsi(4u, true);
    assert(ic.timer(0u) != nullptr);
    ic.timer(0u)->set_vec(0x65u);
    ic.timer(0u)->set_masked(false);
    ic.timer(0u)->arm_once(500u);
    ic.clear_state();
    assert(ic.has_cpu(0u) && !ic.has_cpu(1u) && !ic.has_cpu(2u) && ic.cpu_count() == 1u);
    assert(!ic.next_irq(0u, vec));
    assert(!ic.timer(0u)->armed() && !ic.poll_timer(0u, 1000u));
    ic.set_gsi(4u, true);  // GSI 4 was cleared by clear_state().
    assert(!ic.next_irq(0u, vec));

    // Rebind CPU 2: zero stale IRQ / timer / Remote-IRR state survives from prior lifetime.
    ic.admit_cpu(2u);
    assert(ic.has_cpu(2u) && ic.cpu_count() == 2u);
    assert(!ic.next_irq(2u, vec));
    assert(!ic.timer(2u)->armed() && !ic.poll_timer(2u, 1000u));
    assert(ic.gsi(11u)->masked && !ic.gsi(11u)->remote_irr);
    ic.set_gsi(11u, false);

    // Now also admit CPU 1 so CPUs {0, 1, 2} are all bound for full GSI/EOI/broadcast tests.
    ic.admit_cpu(1u);
    assert(ic.cpu_count() == 3u);

    // Edge-triggered GSI 1 -> CPU 0 vector 0x31.
    assert(ic.configure_gsi(1u, 0x31u, 0u, false, false));
    ic.set_gsi(1u, true);
    ic.set_gsi(1u, true);
    assert(ic.next_irq(0u, vec) && vec == 0x31u);
    ic.eoi(0u);
    assert(!ic.next_irq(0u, vec));
    ic.set_gsi(1u, false);
    ic.set_gsi(1u, true);
    assert(ic.next_irq(0u, vec) && vec == 0x31u);
    ic.eoi(0u);

    // Level-triggered GSI 11 -> CPU 1 vector 0x44: LAPIC register EOI (0xb0) & direct eoi().
    assert(ic.configure_gsi(11u, 0x44u, 1u, true, false));
    ic.set_gsi(11u, true);
    assert(ic.gsi(11u)->remote_irr);
    assert(ic.next_irq(1u, vec) && vec == 0x44u);
    assert(ic.lapic(1u)->wr(vlapic::reg_eoi, 0u));
    assert(ic.gsi(11u)->remote_irr);
    assert(ic.next_irq(1u, vec) && vec == 0x44u);
    ic.lapic(1u)->eoi();
    assert(ic.gsi(11u)->remote_irr);
    assert(ic.next_irq(1u, vec) && vec == 0x44u);
    ic.set_gsi(11u, false);
    assert(ic.lapic(1u)->wr(vlapic::reg_eoi, 0u));
    assert(!ic.gsi(11u)->remote_irr);
    assert(!ic.next_irq(1u, vec));
    ic.set_gsi(11u, true);
    assert(ic.gsi(11u)->remote_irr);
    assert(ic.next_irq(1u, vec) && vec == 0x44u);
    ic.set_gsi(11u, false);
    ic.eoi(1u);
    assert(!ic.gsi(11u)->remote_irr);

    // Atomic broadcast preflight: CPU 2 has level vector 0x62 pending -> broadcast edge 0x62 fails atomically.
    assert(ic.lapic(2u)->inject(0x62u, vlapic::mode_fixed_level));
    assert(!ic.send_ipi(0u, {0u, 0x62u, vlapic::mode_fixed_edge, true}));
    assert(!ic.next_irq(1u, vec));
    assert(ic.next_irq(2u, vec) && vec == 0x62u);
    assert(!ic.send_ipi(0u, {0u, 0x62u, vlapic::mode_fixed_edge, true}));
    assert(!ic.next_irq(1u, vec));
    ic.eoi(2u);

    // Clean broadcast succeeds for all peers excluding src=0.
    assert(ic.send_ipi(0u, {0u, 0x61u, vlapic::mode_fixed_edge, true}));
    assert(!ic.next_irq(0u, vec));
    assert(ic.next_irq(1u, vec) && vec == 0x61u);
    assert(ic.next_irq(2u, vec) && vec == 0x61u);
    ic.eoi(1u);
    ic.eoi(2u);

    // Timer poll integration into virq.
    auto *tmr = ic.timer(0u);
    assert(tmr != nullptr);
    tmr->set_vec(0x70u);
    tmr->set_masked(false);
    tmr->arm_once(1000u);
    assert(!ic.poll_timer(0u, 999u));
    assert(ic.poll_timer(0u, 1000u));
    assert(ic.next_irq(0u, vec) && vec == 0x70u);
    ic.eoi(0u);
}

int main() {
    test_vlapic();
    test_vtimer();
    test_virq_sparse_lifecycle_and_vm();
    return 0;
}
