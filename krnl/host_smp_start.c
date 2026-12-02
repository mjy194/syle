#include "../include/syle/host_smp_boot.h"

enum host_ap_start_result host_smp_start_ap(const struct host_apic *apic,
    uint32_t target, uint64_t trampoline, const unsigned *online,
    const uint32_t *fault_valid) {
    if (!apic || !online || !fault_valid || !trampoline ||
        (trampoline & 4095) || trampoline >= 0x100000 ||
        (!apic->x2apic && (!apic->registers || target > 255)) ||
        __atomic_load_n(online, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(fault_valid, __ATOMIC_ACQUIRE))
        return HOST_AP_START_INVALID;
    const uint32_t sipi = 0x600 | (uint32_t)(trampoline >> 12);
    if (!host_apic_send(apic, target, 0xc500) || !host_smp_boot_delay(11932) ||
        !host_apic_send(apic, target, 0x8500) || !host_smp_boot_delay(239) ||
        !host_apic_send(apic, target, sipi) || !host_smp_boot_delay(239) ||
        !host_apic_send(apic, target, sipi))
        return HOST_AP_START_SEND;
    unsigned attempt = 0;
    while (!__atomic_load_n(online, __ATOMIC_ACQUIRE)) {
        if (attempt++ == 2000 ||
            __atomic_load_n(fault_valid, __ATOMIC_ACQUIRE) ||
            !host_smp_boot_delay(1193))
            return HOST_AP_START_WAIT;
    }
    return HOST_AP_STARTED;
}
