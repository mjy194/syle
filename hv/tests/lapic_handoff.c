#include "../../hvpp/vm/vcpu/lapic_handoff.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    struct guest_apic source, target;
    guest_apic_init_mode(&source, 0, false);
    source.irq.svr = 0x1ff;
    source.irq.tpr = 0x30;
    source.ldr = 0x02000000;
    source.nmi_pending = true;
    assert(guest_apic_enqueue(&source, 0x80, true));
    struct ftis_session session = {.ready = true, .owner = {
        .ready = true, .masked = true, .origin = 100,
        .deadline_bus = 3 * FTI_PERIOD_BUS}};
    for (unsigned fault = 0; fault < 14; fault++) {
        struct ftis_session bad = session;
        bool inflight = false;
        switch (fault) {
        case 0: bad.ready = false; break;
        case 1: bad.failed = true; break;
        case 2: bad.busy = true; break;
        case 3: bad.active_attempt = 1; break;
        case 4: bad.owner.ready = false; break;
        case 5: bad.owner.terminal = true; break;
        case 6: bad.owner.masked = false; break;
        case 7: bad.owner.pending = true; break;
        case 8: bad.owner.in_service = true; break;
        case 9: bad.owner.reserved = true; break;
        case 10: bad.owner.origin++; break;
        case 11: inflight = true; break;
        case 12: bad.event.phase = LEI_STAGED; break;
        case 13: bad.event.armed = true; break;
        }
        memset(&target, 0xa5, sizeof target);
        struct guest_apic before = target, source_before = source;
        struct ftis_session bad_before = bad;
        assert(!firmware_lapic_prepare_handoff(&target, &source, &bad, 100, inflight));
        assert(!memcmp(&target, &before, sizeof target));
        assert(!memcmp(&source, &source_before, sizeof source));
        assert(!memcmp(&bad, &bad_before, sizeof bad));
    }
    assert(!firmware_lapic_prepare_handoff(&source, &source, &session, 100, false));
    struct guest_apic unchanged = source;
    assert(firmware_lapic_prepare_handoff(&target, &source, &session, 100, false));
    assert(!memcmp(&source, &unchanged, sizeof source));
    struct lapic_timer converted = target.timer;
    target.timer = source.timer;
    assert(!memcmp(&target, &source, sizeof target));
    target.timer = converted;
    assert(target.timer.deadline == 3 * FTI_PERIOD_BUS * LAPIC_TIMER_BASE_TICKS);
    assert(target.timer.period == FTI_PERIOD_BUS * LAPIC_TIMER_BASE_TICKS);
    assert(target.timer.guest_profile && target.timer.periodic_supported);
    uint8_t vector = 0xaa;
    uint64_t deadline = target.timer.deadline;
    assert(lapic_timer_poll(&target.timer, deadline - 1, &vector) == LAPIC_TIMER_NONE);
    assert(lapic_timer_poll(&target.timer, deadline, &vector) == LAPIC_TIMER_MASKED);
    assert(vector == 0xaa && target.timer.deadline == deadline + target.timer.period);
    struct guest_apic before = target;
    session.owner.deadline_bus = UINT64_MAX / LAPIC_TIMER_BASE_TICKS + 1;
    assert(!firmware_lapic_prepare_handoff(&target, &source, &session, 100, false));
    assert(!memcmp(&target, &before, sizeof target));
    puts("LAPIC handoff: rejection retention, register preservation and timer phase PASS");
}
