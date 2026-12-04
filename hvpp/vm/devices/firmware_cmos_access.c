#include "../../hv/hw_field.h"
#include "firmware_cmos_access.h"

static bool canonical(uint64_t address) {
    return address <= UINT64_C(0x7fffffffffff) ||
           address >= UINT64_C(0xffff800000000000);
}

static enum fat_result fail(struct fcr_access_guard *guard, struct fcr_state *rtc) {
    guard->failed = true;
    guard->busy = false;
    if (rtc) rtc->failed = true;
    return FAT_FATAL;
}

static bool select_access(enum fcr_access_kind kind, const struct fcr_state *rtc,
                          uint64_t accumulator, uint16_t *port, uint64_t *value) {
    *port = 0x71;
    *value = accumulator;
    switch (kind) {
    case FCR_READ_INDEX:
        *port = 0x70;
        *value = (accumulator & ~UINT64_C(255)) | rtc->rtc.index |
                 (rtc->rtc.nmi_mask ? 0x80 : 0);
        return true;
    case FCR_READ_ALARM:
        *value = accumulator & ~UINT64_C(255);
        return rtc->rtc.index == 1 || rtc->rtc.index == 3 || rtc->rtc.index == 5;
    case FCR_WRITE_RATE:
        return rtc->rtc.index == 10 && (uint8_t)accumulator == 0x26;
    case FCR_WRITE_VALID:
        return rtc->rtc.index == 13 && (uint8_t)accumulator == 0;
    }
    return false;
}

enum fat_result fcr_access(enum fcr_access_kind kind, struct fcr_access_guard *guard,
    struct fcr_state *rtc, uint64_t registers[15], const struct fat_exit *exit,
    unsigned length, unsigned cpl, const uint8_t *bytes, size_t available,
    bool exclusive, void *context, lei_write write) {
    if (!exclusive) return FAT_REJECTED;
    if (guard && guard->busy) return fail(guard, rtc);
    if (!guard || guard->failed || !rtc || !rtc->ready || rtc->failed ||
        rtc->rtc.failed || !rtc->memory.ready || rtc->memory.above16_low ||
        rtc->memory.above16_high != FCMI_ABOVE16_HIGH || rtc->rtc.index > 127 ||
        (rtc->rtc.status_c & ~0x50) || !rtc->epoch || rtc->last < rtc->origin ||
        !registers || !exit || !bytes || !available || !write || cpl || length != 1 ||
        exit->reason != 30 || exit->vectoring || exit->entry_event || exit->blocking ||
        exit->pending_debug || exit->dr7 != 0x400 || !(exit->rflags & 2) ||
        (exit->rflags & ~UINT64_C(0x250ed7)) || !canonical(exit->rip) ||
        exit->rip == UINT64_MAX || !canonical(exit->rip + 1))
        return FAT_REJECTED;

    uint16_t port;
    uint64_t value;
    if (!select_access(kind, rtc, registers[0], &port, &value)) return FAT_REJECTED;
    bool input = kind == FCR_READ_INDEX || kind == FCR_READ_ALARM;
    uint64_t qualification = ((uint64_t)port << 16) | (input ? 8 : 0);
    if (bytes[0] != (input ? 0xec : 0xee) || exit->qualification != qualification ||
        (uint16_t)registers[3] != port)
        return FAT_REJECTED;

    guard->busy = true;
    if (exit->rflags & 0x10000) {
        if (!write(context, syle_hw_field_id(SYLE_HW_GUEST_RFLAGS), exit->rflags & ~UINT64_C(0x10000)) ||
            guard->failed || !guard->busy || rtc->failed)
            return fail(guard, rtc);
    }
    if (!write(context, syle_hw_field_id(SYLE_HW_GUEST_RIP), exit->rip + 1) ||
        guard->failed || !guard->busy || rtc->failed)
        return fail(guard, rtc);
    guard->busy = false;
    if (input) registers[0] = value;
    return FAT_COMMITTED;
}
