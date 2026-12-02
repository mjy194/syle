#include "../../include/syle/host_smp_boot.h"
#include "../smp_acpi.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct syle_boot_info boot;
static struct smp_acpi_topology firmware;
static uint64_t base;
static uint32_t bsp;
static bool accepted;
static unsigned id_calls, parser_calls;
uint64_t host_apic_base(void) { return base; }
uint32_t host_apic_boot_id(bool x2) {
    assert(x2 == ((base & 0xd00) == 0xd00));
    id_calls++;
    return bsp;
}
bool host_smp_boot_read(void *ctx, uint64_t pa, void *dst, size_t n) {
    (void)ctx; (void)pa; (void)dst; (void)n;
    assert(0); return false;
}
bool smp_acpi_available(uint64_t rsdp, uint32_t id, bool x2,
    smp_acpi_read_fn read, void *ctx, struct smp_acpi_topology *out) {
    assert(rsdp == boot.acpi_rsdp && id == bsp);
    assert(x2 == ((base & 0xd00) == 0xd00));
    assert(read == host_smp_boot_read && ctx == &boot);
    parser_calls++;
    *out = firmware;
    return accepted;
}
static void failure(enum host_topology_result expected) {
    struct host_cpu_topology out, before;
    memset(&out, 0xa5, sizeof(out));
    memcpy(&before, &out, sizeof(out));
    assert(host_smp_discover(&boot, &out) == expected);
    assert(memcmp(&out, &before, sizeof(out)) == 0);
}
int main(void) {
    boot.acpi_rsdp = 0x123400;
    base = 0xfee00900;
    bsp = 7;
    accepted = true;
    firmware.lapic_base = 0xfee00000;
    firmware.enabled_count = 2;
    for (unsigned i = 0; i < HOST_AP_LIMIT; i++) firmware.ap_ids[i] = 42 + i;
    assert(host_smp_discover(NULL, NULL) == HOST_TOPOLOGY_ACPI);
    assert(host_smp_discover(&boot, NULL) == HOST_TOPOLOGY_ACPI);
    assert(!id_calls && !parser_calls);
    base = 0xfee00000;
    failure(HOST_TOPOLOGY_APIC_MODE);
    assert(!id_calls && !parser_calls);
    base = 0xfee00900;
    accepted = false;
    failure(HOST_TOPOLOGY_ACPI);
    accepted = true;
    firmware.lapic_base += 4096;
    failure(HOST_TOPOLOGY_ACPI);
    firmware.lapic_base -= 4096;
    firmware.enabled_count = 0;
    failure(HOST_TOPOLOGY_ACPI);
    for (unsigned mode = 0; mode < 2; mode++) {
        base = mode ? 0xfee00d00 : 0xfee00900;
        bsp = mode ? 0x1234 : 7;
        for (unsigned n = 1; n <= HOST_AP_LIMIT + 3; n++) {
            struct host_cpu_topology out;
            memset(&out, 0xa5, sizeof(out));
            firmware.enabled_count = n;
            assert(host_smp_discover(&boot, &out) == HOST_TOPOLOGY_OK);
            assert(out.bsp_id == bsp && out.x2apic == (bool)mode);
            assert(out.lapic_base == firmware.lapic_base && out.enabled_count == n);
            for (unsigned i = 0; i < HOST_AP_LIMIT; i++)
                assert(out.ap_ids[i] == (i < n - 1 ? firmware.ap_ids[i] : 0));
        }
    }
    puts("host SMP topology admission PASS");
}
