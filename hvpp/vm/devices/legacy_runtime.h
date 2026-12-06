#ifndef SYLE_VM_DEVICES_LEGACY_RUNTIME_H
#define SYLE_VM_DEVICES_LEGACY_RUNTIME_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

    struct lpit2;
    struct vm_device_state;
    struct fct_state;
    struct ioapic;
    typedef bool (*syle_legacy_irq_line)(struct ioapic *, unsigned, bool);

    bool syle_legacy_tick(struct vm_device_state *, const struct fct_state *, syle_legacy_irq_line);
    bool syle_legacy_init(struct vm_device_state *, uint8_t sources, bool replay_periodic,
                          const struct fct_state *, syle_legacy_irq_line);
    bool syle_legacy_pit2_io(struct lpit2 *, bool *ready, uint64_t reference, uint64_t origin, uint64_t[15],
                             uint64_t rip, uint64_t qualification, unsigned length,
                             bool (*write)(void *, uint32_t, uint64_t));
#ifdef __cplusplus
}
#endif

#endif
