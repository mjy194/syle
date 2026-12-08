#ifndef SYLE_DEVICES_RTC_H
#define SYLE_DEVICES_RTC_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct lrtc_state {
    uint64_t tick, calendar_offset;
    uint8_t index, status_c;
    uint8_t weekday_offset;
    bool nmi_mask, failed, calendar_writable;
};

bool lrtc_calendar_register(unsigned index);
void lrtc_init(struct lrtc_state *);
bool lrtc_io(struct lrtc_state *, uint64_t gpr[15], uint64_t rip, unsigned cpl, uint64_t reason,
             uint64_t qualification, unsigned length, uint64_t tick, void *, bool (*write)(void *, uint32_t, uint64_t));

#ifdef __cplusplus
}
#endif
#endif /* SYLE_DEVICES_RTC_H */
