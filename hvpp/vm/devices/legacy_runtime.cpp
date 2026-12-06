#include "legacy_runtime.h"
#include "../bus_legacy.h"

#include "../legacy_disk_runtime.h"
#include "pio_adapters.h"
#include "state.h"

extern "C" {
#include "../../../hv/firmware_clock_apic_transaction.h"
}

bool syle_legacy_tick(vm_device_state *dev, const fct_state *clock, syle_legacy_irq_line line) {
    if (!dev->legacy_ready)
        return true;
    uint64_t tick;
    if (!syle_ldr_pit_tick(clock->reference, clock->clock.timer.origin, LPIT_HZ, &tick))
        return false;
    if (line && !syle_bus_tick_hpet(dev, clock->reference, line))
        return false;
    return lpd_tick(&dev->legacy, tick);
}

bool syle_legacy_init(vm_device_state *dev, uint8_t sources, bool replay_periodic,
                      const fct_state *clock, syle_legacy_irq_line line) {
    auto &domain = dev->legacy;
    if (dev->legacy_ready || !lpd_init_sources(&domain, reinterpret_cast<uintptr_t>(&domain), sources))
        return false;
    if (replay_periodic)
        domain.replay_periodic = true;
    dev->legacy_ready = true;
    return syle_legacy_tick(dev, clock, line);
}

bool syle_legacy_pit2_io(lpit2 *pit, bool *ready, uint64_t reference, uint64_t origin, uint64_t gpr[15], uint64_t rip,
                         uint64_t qualification, unsigned length, bool (*write)(void *, uint32_t, uint64_t)) {
    uint64_t tick;
    if (!syle_ldr_pit_tick(reference, origin, LPIT_HZ, &tick))
        return false;
    if (!*ready) {
        if (!lpit2_init(pit, tick))
            return false;
        *ready = true;
    }
    return lpit2_io(pit, gpr, rip, 0, 30, qualification, length, tick, nullptr, write) == LPIT_COMMITTED;
}
