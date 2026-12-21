#include <cassert>
#include <cstdint>
#include <cstdio>

#include "../vm/devices/acpi_tables.h"

namespace {
    uint32_t le32(const uint8_t *p) {
        return static_cast<uint32_t>(p[0]) |
               (static_cast<uint32_t>(p[1]) << 8u) |
               (static_cast<uint32_t>(p[2]) << 16u) |
               (static_cast<uint32_t>(p[3]) << 24u);
    }
    uint8_t checksum(const uint8_t *p, uint32_t n) {
        uint8_t sum = 0u;
        for (uint32_t i = 0u; i < n; ++i)
            sum = static_cast<uint8_t>(sum + p[i]);
        return sum;
    }
}

int main() {
    uint8_t tables[SYLE_ACPI_WIN_TABLES_CAPACITY]{};
    uint8_t loader[SYLE_ACPI_WIN_LOADER_BYTES]{};
    uint8_t directory[SYLE_ACPI_WIN_DIRECTORY_BYTES]{};
    uint32_t tables_size = 0u;
    assert(syle_acpi_build_full_fwcfg(4u, tables, sizeof tables, &tables_size,
                                      loader, sizeof loader, directory, sizeof directory));

    constexpr uint32_t dsdt_offset = 128u;
    const uint32_t dsdt_size = le32(tables + dsdt_offset + 4u);
    const uint32_t hpet_offset = dsdt_offset + dsdt_size;
    const uint8_t *hpet = tables + hpet_offset;
    assert(hpet[40] == 0u && hpet[41] == 64u && hpet[42] == 0u && hpet[43] == 0u);
assert(hpet[44] == 0u && hpet[45] == 0u && hpet[46] == 0xd0u && hpet[47] == 0xfeu);
    const uint32_t fadt_offset = hpet_offset + 56u;
    const uint32_t madt_offset = fadt_offset + 244u;
    const uint32_t madt_size = le32(tables + madt_offset + 4u);
    assert((le32(tables + fadt_offset + 112u) & (1u << 10)) == 0u);
    assert(tables[madt_offset + 44u] == 1u && tables[madt_offset + 45u] == 12u);
    assert(tables[madt_offset + 46u] == 0u && tables[madt_offset + 47u] == 0u);
    const uint8_t *iso0 = tables + madt_offset + 56u + 8u * 4u;
    assert(iso0[0] == 2u && iso0[1] == 10u && iso0[2] == 0u && iso0[3] == 0u && le32(iso0 + 4u) == 2u);
    assert(checksum(tables + madt_offset, madt_size) == 0u);
    assert(loader[8u * 128u + 120u] == 8u);
    assert(loader[9u * 128u] == 3u);
    assert(loader[9u * 128u + 4u + 56u] == static_cast<uint8_t>((fadt_offset + 9u) & 0xffu));
    assert(checksum(tables + dsdt_offset, dsdt_size) == 0u);
    assert(checksum(hpet, 56u) == 0u);
    assert(tables_size > hpet_offset + 56u);

    syle::vm_devices::plat_conf custom{};
    custom.hpet_period_fs = UINT64_C(50000000);
    custom.hpet_capabilities = UINT64_C(0x12345678);
    syle::vm_devices::acpi_table_layout custom_layout{};
    assert(syle::vm_devices::acpi_builder::build_full_tables(custom, tables, sizeof tables, custom_layout));
    const uint8_t *custom_hpet = tables + custom_layout.hpet_offset;
    assert(le32(custom_hpet + 36u) == static_cast<uint32_t>(custom.hpet_capabilities));

    custom.hpet_period_fs = UINT64_C(0x100000000);
    assert(!custom.valid());

    std::puts("acpi_tables: valid DSDT checksum and HPET GAS PASS");
    return 0;
}
