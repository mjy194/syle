#include "../../hv/abi/hw_field.h"
extern "C" {
#include "firmware_cmos_access.h"
}

namespace {

    constexpr bool canonical(uint64_t address) noexcept {
        return address <= UINT64_C(0x7fffffffffff) || address >= UINT64_C(0xffff800000000000);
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
