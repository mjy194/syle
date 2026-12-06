#ifndef SYLE_DEVICE_PIT_CHANNEL2_H
#define SYLE_DEVICE_PIT_CHANNEL2_H
#include <stdbool.h>
#include <stdint.h>

#define LPIT_HZ UINT64_C(1193182)
#ifdef __cplusplus
extern "C" {
#endif

struct lpit2 {
        uint64_t ticks;
        uint32_t count, reload;
        uint8_t low;
        bool gate, speaker, out, programmed, write_high, read_high, loading, waiting, failed;
};

/* Virtual monotonic 1193182Hz ticks, not host cycles. Fresh model required.
 * 8254 channel2 mode0 binary low/high only; no channel0/1/refresh/NMI emulation. */
bool lpit2_init(struct lpit2 *, uint64_t tick);
/* Advance only the device clock; no synthetic CPU TSC scaling limit. */
bool lpit2_advance(struct lpit2 *, uint64_t tick);
bool lpit2_access(struct lpit2 *, uint16_t port, bool write, uint8_t *, uint64_t tick);
#ifdef __cplusplus
}
#endif
#endif
