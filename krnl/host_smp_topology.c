#include "../include/syle/host_smp_boot.h"
#include "smp_acpi.h"

enum host_topology_result host_smp_discover(const struct syle_boot_info *boot,
    struct host_cpu_topology *out) {
    if (!boot || !out) return HOST_TOPOLOGY_ACPI;
    uint64_t base = host_apic_base();
    bool x2apic = (base & 0xd00) == 0xd00;
    if ((base & 0xd00) != 0x900 && !x2apic) return HOST_TOPOLOGY_APIC_MODE;
    uint32_t bsp = host_apic_boot_id(x2apic);
    struct smp_acpi_topology found;
    if (!smp_acpi_available(boot->acpi_rsdp, bsp, x2apic,
        host_smp_boot_read, (void *)boot, &found) || !found.enabled_count ||
        found.lapic_base != (base & UINT64_C(0xfffff000)))
        return HOST_TOPOLOGY_ACPI;
    struct host_cpu_topology next = {
        .lapic_base = found.lapic_base, .bsp_id = bsp,
        .enabled_count = found.enabled_count, .x2apic = x2apic
    };
    unsigned count = found.enabled_count - 1;
    if (count > HOST_AP_LIMIT) count = HOST_AP_LIMIT;
    for (unsigned i = 0; i < count; i++) next.ap_ids[i] = found.ap_ids[i];
    *out = next;
    return HOST_TOPOLOGY_OK;
}
