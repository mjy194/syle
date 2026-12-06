#ifndef SYLE_VM_DEVICES_LEGACY_RUNTIME_H
#define SYLE_VM_DEVICES_LEGACY_RUNTIME_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

    struct lpd_domain;
    struct lpit2;
    struct vm_device_state;
    struct ioapic;

    struct syle_legacy_clock {
            uint64_t reference, origin;
            struct vm_device_state *hpet_device;
            bool (*irq_line)(struct ioapic *, unsigned, bool);
    };

    bool syle_legacy_tick(struct lpd_domain *, bool ready, const struct syle_legacy_clock *);
    bool syle_legacy_init(struct lpd_domain *, bool *ready, uint8_t sources, bool replay_periodic,
                          const struct syle_legacy_clock *);
    bool syle_legacy_pit2_io(struct lpit2 *, bool *ready, uint64_t reference, uint64_t origin, uint64_t[15],
                             uint64_t rip, uint64_t qualification, unsigned length,
                             bool (*write)(void *, uint32_t, uint64_t));
#ifdef __cplusplus
}
#endif

#endif
