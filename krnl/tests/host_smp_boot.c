#include "../../include/syle/host_smp_boot.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t ram[8192];
void *paging_phys_to_virt(uint64_t physical) {
    return physical >= 0x8000 && physical < 0xa000 ? ram + physical - 0x8000 : 0;
}
int main(void) {
    uint32_t registers[1024] = {0};
    struct host_apic apic = {.registers = registers};
    registers[0x20/4] = 7u << 24;
    registers[0xf0/4] = 0xa5000000;
    registers[0x80/4] = 0xff;
    assert(host_apic_id(&apic) == 7);
    host_apic_init_local(&apic);
    assert(!registers[0x80/4] && registers[0xf0/4] == 0xa50001ff);
    registers[0xb0/4] = 1;
    host_apic_eoi(&apic); assert(!registers[0xb0/4]);
    assert(host_apic_send(&apic, 9, 0x40));
    assert(registers[0x310/4] == 9u << 24 && registers[0x300/4] == 0x40);
    /* Busy ICR times out without replacing a previous destination/command. */
    registers[0x300/4] = 1u << 12;
    assert(!host_apic_send(&apic, 10, 0x41));
    assert(registers[0x310/4] == 9u << 24 && registers[0x300/4] == 1u << 12);

    uint8_t descriptor[40] = {0};
    uint32_t type = 2; uint64_t base = 0x8000, pages = 2, attributes = 8;
    memcpy(descriptor, &type, 4); memcpy(descriptor+8, &base, 8);
    memcpy(descriptor+24, &pages, 8); memcpy(descriptor+32, &attributes, 8);
    struct syle_boot_info boot = {.memory_map = (uintptr_t)descriptor,
        .memory_map_bytes = sizeof descriptor, .descriptor_size = sizeof descriptor,
        .ap_trampoline = {.base = 0x8000, .size = 4096}};
    assert(host_smp_trampoline_owned(&boot));
    ram[4095] = 0x5a; ram[4096] = 0xa5;
    uint8_t output[2] = {0};
    assert(host_smp_boot_read(&boot, 0x8fff, output, 2));
    assert(output[0] == 0x5a && output[1] == 0xa5);
    assert(!host_smp_boot_read(&boot, 0x9fff, output, 2));
    assert(!host_smp_boot_read(&boot, UINT64_MAX, output, 2));
    assert(!host_smp_boot_read(&boot, 0x8000, output, 0));
    assert(output[0] == 0x5a && output[1] == 0xa5);
    boot.ap_trampoline.base = 0x8001;
    assert(!host_smp_trampoline_owned(&boot));
    boot.ap_trampoline.base = 0x8000;
    attributes = 8 | 0x20000; memcpy(descriptor+32, &attributes, 8);
    assert(!host_smp_trampoline_owned(&boot));
    attributes = 8 | 0x2000; memcpy(descriptor+32, &attributes, 8);
    assert(!host_smp_boot_read(&boot, 0x8000, output, 2));
    puts("host SMP service: xAPIC registers/ICR timeout and boot-map bounds PASS (mock only)");
}
