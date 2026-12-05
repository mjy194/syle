extern "C" {
    #include "../../../hv/lapic_timer.h"
}
#include "lapic_handoff.h"

bool firmware_lapic_prepare_handoff(struct guest_apic *target, const struct guest_apic *source,
                                    const struct ftis_session *session, uint64_t clock_origin, bool delivery_inflight) {
    if (!target || !source || target == source || !session || delivery_inflight || !session->ready || session->failed ||
        session->busy || session->active_attempt || session->event.phase != LEI_IDLE || session->event.armed)
        return false;
    const struct fti_owner *owner = &session->owner;
    if (!owner->ready || owner->terminal || !owner->masked || owner->pending || owner->in_service || owner->reserved ||
        owner->origin != clock_origin || owner->deadline_bus > UINT64_MAX / LAPIC_TIMER_BASE_TICKS)
        return false;

    struct guest_apic next = *source;
    lapic_timer_init_guest(&next.timer, 0);
    next.timer.lvt = (3u << 16) | FTI_VECTOR;
    next.timer.divide = 0xb;
    next.timer.initial = FTI_PERIOD_BUS;
    next.timer.period = FTI_PERIOD_BUS * LAPIC_TIMER_BASE_TICKS;
    next.timer.deadline = owner->deadline_bus * LAPIC_TIMER_BASE_TICKS;
    next.timer.armed = true;
    *target = next;
    return true;
}
