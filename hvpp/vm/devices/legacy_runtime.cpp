#include "legacy_runtime.h"
#include "../bus_legacy.h"

#include "../legacy_disk_runtime.h"
#include "pio_adapters.h"

bool syle_legacy_tick(lpd_domain *domain, bool ready, const syle_legacy_clock *clock) {
    if (!ready)
        return true;
    uint64_t tick;
    if (!syle_ldr_pit_tick(clock->reference, clock->origin, LPIT_HZ, &tick))
        return false;
    if (clock->hpet_device && (!clock->irq_line || !syle_bus_tick_hpet(clock->hpet_device, clock->reference, clock->irq_line)))
        return false;
    return lpd_tick(domain, tick);
}

bool syle_legacy_init(lpd_domain *domain, bool *ready, uint8_t sources, bool replay_periodic,
                      const syle_legacy_clock *clock) {
    if (*ready || !lpd_init_sources(domain, reinterpret_cast<uintptr_t>(domain), sources))
        return false;
    if (replay_periodic)
        domain->replay_periodic = true;
    *ready = true;
    return syle_legacy_tick(domain, *ready, clock);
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
