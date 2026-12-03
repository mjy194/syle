#ifndef SYLE_DEVICE_HPET_H
#define SYLE_DEVICE_HPET_H
#ifdef __cplusplus
    extern "C" {
#endif

#include "../../../hv/firmware_hpet_irq.h"

    /* Restricted platform HPET: 10 MHz, 32-bit visible counter, three comparator
     * registers; optional timer 0 uses the existing edge-triggered GSI 3 model.
     * The machine selects capabilities at initialization, independently of OS.
     * Caller serializes accesses and supplies validated monotonic 100 ns time. */
    struct hpet_device {
            uint64_t count;
            uint32_t compare[3];
            struct firmware_hpet_irq irq;
            uint64_t started;
            bool enabled, timer0_irq;
    };

    void hpet_init(struct hpet_device *, bool timer0_irq);
    /* Poll commits comparator advancement before reporting an IRQ edge. Caller
     * must deliver that edge or stop execution; polling again is not a retry. */
    bool hpet_poll(struct hpet_device *, uint64_t now, bool *edge);

    /* Serialized delivery state, separate from hardware-visible registers.
     * pending records an edge whose external delivery has not been confirmed.
     * A callback failure may have partially asserted IRQ routing: latch failed
     * and retain pending, never replay. Reset only after VM/device teardown. */
    struct hpet_delivery {
            bool busy, failed, pending;
    };

    bool hpet_poll_deliver(struct hpet_device *, struct hpet_delivery *, uint64_t now, void *context,
                           bool (*pulse)(void *));
    /* Register semantics only. Does not decode instructions, inject interrupts,
     * sample host clocks, or advance RIP. Poll before access in the IRQ profile. */
    bool hpet_access(struct hpet_device *, uint64_t now, unsigned offset, unsigned width, bool write, uint64_t *value);

    struct hpet_access_guard {
            bool busy, failed;
    };

    /* Stage register changes, commit the guest instruction, then publish device
     * state. Commit failure may leave partial architectural writes: latch failed
     * and forbid retry. Callback must not access this device through another path.
     * IRQ/time advancement happens before this operation and is not rolled back. */
    bool hpet_access_commit(struct hpet_device *, struct hpet_access_guard *, uint64_t now, unsigned offset,
                            unsigned width, bool write, uint64_t value, void *context,
                            bool (*commit)(void *, uint64_t));
#ifdef __cplusplus
    }
#endif

#endif
