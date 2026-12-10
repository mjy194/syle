#include "../../../hv/firmware_cmos.h"
#include "../../../hv/firmware_cmos_memory.h"
#include "../../hv/abi/hw_field.h"
extern "C" {
#include "firmware_cmos_access.h"
}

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

// --- Folded from firmware_cmos_memory.cpp ---
namespace {

constexpr bool same(const fwl_region *a, const fwl_region *b) noexcept {
    return a->base == b->base && a->size == b->size && a->kind == b->kind && a->read == b->read &&
           a->write == b->write && a->execute == b->execute;
}

}  // namespace

bool fcmi_init(fcmi_state *s, const fwl_plan *p) {
    if (!s || s->ready || s->above16_low || s->above16_high || !p || p->ram.base || p->ram.size != FWM_RAM_SIZE)
        return false;
    const fwl_request request{p->ram.size, p->code.size, p->vars.size, 32};
    fwl_plan canonical{};
    if (!fwl_plan_build(&request, &canonical) || !same(&p->ram, &canonical.ram) || !same(&p->vars, &canonical.vars) ||
        !same(&p->code, &canonical.code) || p->reset_linear != canonical.reset_linear ||
        p->reset_code_offset != canonical.reset_code_offset)
        return false;
    const uint64_t units = (p->ram.size - UINT64_C(0x1000000)) >> 16;
    *s = fcmi_state{static_cast<uint8_t>(units), static_cast<uint8_t>(units >> 8), true};
    return true;
}

bool fcmi_read(const fcmi_state *s, uint8_t index, uint8_t *out) {
    if (!s || !s->ready || !out || s->above16_low || s->above16_high != FCMI_ABOVE16_HIGH)
        return false;
    uint8_t value = 0;
    switch (index) {
        case 0x34:
            value = s->above16_low;
            break;
        case 0x35:
            value = s->above16_high;
            break;
        case 0x5b:
        case 0x5c:
        case 0x5d:
            value = static_cast<uint8_t>(FWM_HIGH_BYTES >> (16 + 8 * (index - 0x5b)));
            break;
        default:
            return false;
    }
    *out = value;
    return true;
}

// --- Folded from firmware_cmos_access.cpp ---
namespace {

    constexpr bool canonical(uint64_t v) noexcept {
        return (v >> 48) == 0 || (v >> 48) == 0xffffu;
    }

    fat_result fail(fcr_access_guard *guard, fcr_state *rtc) noexcept {
        guard->failed = true;
        guard->busy = false;
        if (rtc)
            rtc->failed = true;
        return FAT_FATAL;
    }

    bool select_access(fcr_access_kind kind, const fcr_state *rtc, uint64_t accumulator, uint16_t *port,
                       uint64_t *value) noexcept {
        *port = 0x71u;
        *value = accumulator;
        switch (kind) {
            case FCR_READ_INDEX:
                *port = 0x70u;
                *value = (accumulator & ~UINT64_C(255)) | rtc->rtc.index | (rtc->rtc.nmi_mask ? 0x80u : 0u);
                return true;
            case FCR_READ_ALARM:
                *value = accumulator & ~UINT64_C(255);
                return rtc->rtc.index == 1u || rtc->rtc.index == 3u || rtc->rtc.index == 5u;
            case FCR_WRITE_RATE:
                return rtc->rtc.index == 10u && static_cast<uint8_t>(accumulator) == 0x26u;
            case FCR_WRITE_VALID:
                return rtc->rtc.index == 13u && static_cast<uint8_t>(accumulator) == 0u;
        }
        return false;
    }

}  // namespace

extern "C" enum fat_result fcr_access(enum fcr_access_kind kind, struct fcr_access_guard *guard, struct fcr_state *rtc,
                                      uint64_t registers[15], const struct fat_exit *exit, unsigned length,
                                      unsigned cpl, const uint8_t *bytes, size_t available, bool exclusive,
                                      void *context, lei_write write) {
    if (!exclusive)
        return FAT_REJECTED;
    if (guard && guard->busy)
        return fail(guard, rtc);
    if (!guard || guard->failed || !rtc || !rtc->ready || rtc->failed || rtc->rtc.failed || !rtc->memory.ready ||
        rtc->memory.above16_low || rtc->memory.above16_high != FCMI_ABOVE16_HIGH || rtc->rtc.index > 127u ||
        (rtc->rtc.status_c & ~0x50u) || !rtc->epoch || rtc->last < rtc->origin || !registers || !exit || !bytes ||
        !available || !write || cpl || length != 1u || exit->reason != 30u || exit->vectoring || exit->entry_event ||
        exit->blocking || exit->pending_debug || exit->dr7 != 0x400u || !(exit->rflags & 2u) ||
        (exit->rflags & ~UINT64_C(0x250ed7)) || !canonical(exit->rip) || exit->rip == UINT64_MAX ||
        !canonical(exit->rip + 1u))
        return FAT_REJECTED;

    uint16_t port = 0;
    uint64_t value = 0;
    if (!select_access(kind, rtc, registers[0], &port, &value))
        return FAT_REJECTED;
    const bool input = (kind == FCR_READ_INDEX || kind == FCR_READ_ALARM);
    const uint64_t qualification = (static_cast<uint64_t>(port) << 16) | (input ? 8u : 0u);
    if (bytes[0] != (input ? 0xecu : 0xeeu) || exit->qualification != qualification ||
        static_cast<uint16_t>(registers[3]) != port)
        return FAT_REJECTED;

    guard->busy = true;
    if (exit->rflags & 0x10000u) {
        if (!write(context, syle_hw_field_id(SYLE_HW_GUEST_RFLAGS), exit->rflags & ~UINT64_C(0x10000)) ||
            guard->failed || !guard->busy || rtc->failed)
            return fail(guard, rtc);
    }
    if (!write(context, syle_hw_field_id(SYLE_HW_GUEST_RIP), exit->rip + 1u) || guard->failed || !guard->busy ||
        rtc->failed)
        return fail(guard, rtc);
    guard->busy = false;
    if (input)
        registers[0] = value;
    return FAT_COMMITTED;
}
