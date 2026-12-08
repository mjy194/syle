#include "../../../hv/firmware_cmos.h"

bool fcr_init(fcr_state *s, const fwl_plan *layout, uint64_t epoch, uint64_t reference) {
    if (!s || s->ready || s->failed || !epoch)
        return false;
    fcmi_state memory{};
    if (!fcmi_init(&memory, layout))
        return false;
    *s = fcr_state{};
    s->memory = memory;
    s->origin = reference;
    s->last = reference;
    s->epoch = epoch;
    s->ready = true;
    lrtc_init(&s->rtc);
    return true;
}

bool fcr_io(fcr_state *s, uint64_t g[15], uint64_t rip, unsigned cpl, uint64_t reason, uint64_t q, unsigned len,
            uint64_t epoch, uint64_t reference, void *ctx, bool (*write)(void *, uint32_t, uint64_t)) {
    if (!s || !s->ready || s->failed)
        return false;
    if (((q >> 16) & 0xffffu) == 0x71u && !(q & 8u) &&
        (!g || !((s->rtc.index == 15 && static_cast<uint8_t>(g[0]) == 0) ||
                 (s->rtc.calendar_writable &&
                  (lrtc_calendar_register(s->rtc.index) ||
                   (s->rtc.index == 11 && static_cast<uint8_t>(g[0]) == 2)))))) {
        s->failed = true;
        return false;
    }
    if (epoch != s->epoch || reference < s->last || reference < s->origin) {
        s->failed = true;
        return false;
    }
    const uint64_t elapsed = reference - s->origin;
    const uint64_t seconds = elapsed / 10000000;
    const uint64_t remainder = elapsed % 10000000;
    if (seconds >= UINT64_C(3155760000)) {
        s->failed = true;
        return false;
    }
    const uint64_t tick = seconds * UINT64_C(1193182) + remainder * UINT64_C(1193182) / 10000000;
    if (!lrtc_io(&s->rtc, g, rip, cpl, reason, q, len, tick, ctx, write)) {
        s->failed = true;
        return false;
    }
    s->last = reference;
    return true;
}
