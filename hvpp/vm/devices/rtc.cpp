#include "rtc.h"

#ifdef LRTC_FIRMWARE_COLD_BOOT
extern "C" {
#include "../../../hv/firmware_cmos_memory.h"
}
#endif

namespace {

constexpr uint64_t kHz = UINT64_C(1193182);
constexpr uint64_t kSeconds = UINT64_C(3155760000); /* 2000..2099 inclusive, 25 leap years. */
constexpr unsigned kMonthDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

constexpr bool canonical(uint64_t x) noexcept {
    return (x >> 47) == 0 || (x >> 47) == 0x1ffffu;
}

constexpr uint8_t bcd(unsigned x) noexcept {
    return static_cast<uint8_t>((x / 10) * 16 + x % 10);
}

constexpr uint64_t periodic(uint64_t t) noexcept {
    return (t / kHz) * 1024 + (t % kHz) * 1024 / kHz;
}

constexpr unsigned days_in_month(unsigned year, unsigned month) noexcept {
    return kMonthDays[month - 1] + (month == 2 && year % 4 == 0 ? 1u : 0u);
}

constexpr uint64_t calendar_seconds(const lrtc_state *s) noexcept {
    return (s->tick / kHz + s->calendar_offset) % kSeconds;
}

void calendar_date(uint64_t days, unsigned *year, unsigned *month, unsigned *day) noexcept {
    *year = 2000;
    while (days >= (*year % 4 ? 365u : 366u)) {
        days -= *year % 4 ? 365u : 366u;
        (*year)++;
    }
    *month = 1;
    while (days >= days_in_month(*year, *month)) {
        days -= days_in_month(*year, *month);
        (*month)++;
    }
    *day = static_cast<unsigned>(days) + 1;
}

bool set_calendar(lrtc_state *s, uint8_t value) noexcept {
    if ((value & 15u) > 9u || (value >> 4) > 9u)
        return false;
    const unsigned n = (value >> 4) * 10u + (value & 15u);
    unsigned year = 0, month = 0, day = 0;
    const uint64_t sec = calendar_seconds(s);
    uint64_t days = sec / 86400;
    unsigned second = static_cast<unsigned>(sec % 60);
    unsigned minute = static_cast<unsigned>(sec / 60 % 60);
    unsigned hour = static_cast<unsigned>(sec / 3600 % 24);
    calendar_date(days, &year, &month, &day);
    switch (s->index) {
        case 0x32:
            return n == year / 100; /* Synthetic calendar spans 2000 through 2099. */
        case 0:
            second = n;
            break;
        case 2:
            minute = n;
            break;
        case 4:
            hour = n;
            break;
        case 6:
            /* Windows may write zero as an unspecified weekday while setting the
             * calendar. Accept it without inventing a weekday or changing the date.
             * Reads keep the existing 1..7 weekday and its normal midnight rollover. */
            if (n == 0)
                return true;
            if (n > 7)
                return false;
            s->weekday_offset = static_cast<uint8_t>((n - 1 + 7 - (days + 6) % 7) % 7);
            return true;
        case 7:
            day = n;
            break;
        case 8:
            month = n;
            break;
        case 9:
            year = 2000 + n;
            break;
        default:
            return false;
    }
    if (second >= 60 || minute >= 60 || hour >= 24 || month < 1 || month > 12 || day < 1 ||
        day > days_in_month(year, month))
        return false;
    const unsigned years = year - 2000;
    days = years * 365u + (years + 3u) / 4u + day - 1u;
    for (unsigned m = 1; m < month; ++m)
        days += days_in_month(year, m);
    const uint64_t target = days * 86400 + hour * 3600 + minute * 60 + second;
    s->calendar_offset = (target + kSeconds - s->tick / kHz) % kSeconds;
    return true;
}

bool read_data(lrtc_state *s, uint8_t *out) noexcept {
    const uint64_t sec = calendar_seconds(s);
    const uint64_t days = sec / 86400;
    unsigned year = 0, month = 0, day = 0;
    calendar_date(days, &year, &month, &day);
    switch (s->index) {
        case 0x32:
            if (!s->calendar_writable)
                return false;
            *out = bcd(year / 100);
            break;
        case 0:
            *out = bcd(static_cast<unsigned>(sec % 60));
            break;
        case 2:
            *out = bcd(static_cast<unsigned>(sec / 60 % 60));
            break;
        case 4:
            *out = bcd(static_cast<unsigned>(sec / 3600 % 24));
            break;
        case 6:
            *out = bcd(static_cast<unsigned>((days + 6 + s->weekday_offset) % 7 + 1));
            break;
        case 7:
            *out = bcd(day);
            break;
        case 8:
            *out = bcd(month);
            break;
        case 9:
            *out = bcd(year % 100);
            break;
#ifdef LRTC_FIRMWARE_COLD_BOOT
        /* Explicit firmware cold-reset profile: no S3 resume/shutdown payload.
         * Private zero shutdown byte with idempotent clear only; never host CMOS access. */
        case 15:
            *out = 0;
            break;
        /* Describe the admitted low RAM in 64 KiB units above 16 MiB. */
        case 0x34:
            *out = 0;
            break;
        case 0x5b:
        case 0x5c:
        case 0x5d:
            *out = static_cast<uint8_t>(FWM_HIGH_BYTES >> (16 + 8 * (s->index - 0x5b)));
            break;
        case 0x35:
            *out = FCMI_ABOVE16_HIGH;
            break;
#endif
        case 10:
            *out = static_cast<uint8_t>(0x26u | ((s->tick % kHz) >= kHz - 292 ? 0x80u : 0u));
            break;
        case 11:
            *out = 2;
            break;
        case 12:
            *out = s->status_c;
            s->status_c = 0;
            break;
        case 13:
            *out = 0x80;
            break;
        default:
            return false;
    }
    return true;
}

}  // namespace

void lrtc_init(lrtc_state *s) {
    if (s)
        *s = lrtc_state{};
}

bool lrtc_calendar_register(unsigned index) {
    return index == 0x32 || index == 0 || index == 2 || index == 4 || (index >= 6 && index <= 9);
}

bool lrtc_io(lrtc_state *s, uint64_t g[15], uint64_t rip, unsigned cpl, uint64_t reason, uint64_t q, unsigned len,
             uint64_t tick, void *ctx, bool (*write)(void *, uint32_t, uint64_t)) {
    if (!s || s->failed)
        return false;
    bool ok = false;
    if (!g || !write || s->index > 127 || (s->status_c & ~0x50u) || tick < s->tick || tick >= kSeconds * kHz || cpl ||
        reason != 30 || (q & ~UINT64_C(0xffff0048)) || !canonical(rip) || rip > UINT64_MAX - len ||
        !canonical(rip + len))
        goto done;
    {
        const unsigned port = static_cast<unsigned>(q >> 16);
        const bool input = (q & 8u) != 0;
        const bool immediate = (q & 64u) != 0;
        if ((port != 0x70 && port != 0x71) ||
            (immediate ? len != 2 : (len != 1 || static_cast<uint16_t>(g[3]) != port)))
            goto done;
        lrtc_state next = *s;
        uint8_t value = static_cast<uint8_t>(g[0]);
        if (tick / kHz > s->tick / kHz)
            next.status_c |= 0x10;
        if (periodic(tick) > periodic(s->tick))
            next.status_c |= 0x40;
        next.tick = tick;
        if (port == 0x70) {
            if (input)
                goto done;
            next.index = value & 127u;
            next.nmi_mask = (value & 128u) != 0;
        } else if (input) {
            if (!read_data(&next, &value))
                goto done;
        } else if (next.calendar_writable && lrtc_calendar_register(next.index)) {
            if (!set_calendar(&next, value))
                goto done;
        } else if (!((next.index == 10 && value == 0x26) || (next.index == 11 && value == 2)
#ifdef LRTC_FIRMWARE_COLD_BOOT
                     /* PlatformPei clears the shutdown byte after testing for S3 (0xfe).
                      * This cold-only profile cannot store or initiate a resume payload. */
                     || (next.index == 15 && value == 0)
#endif
                     )) {
            goto done;
        }
        if (!write(ctx, 0x681e, rip + len))
            goto done;
        *s = next;
        if (input)
            g[0] = (g[0] & ~UINT64_C(255)) | value;
        ok = true;
    }
done:
    if (!ok)
        s->failed = true;
    return ok;
}
