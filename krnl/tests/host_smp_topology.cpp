#include <cassert>
#include <cstdio>
#include <cstring>

#include "../cpu/cpu_topology.cpp"

namespace {
    uint8_t ram[8192];
    uint64_t desc[]{9, 0x8000, 0, 2, 8};
    uint64_t base;
    uint32_t bsp;

    void put(uint8_t *p, uint32_t v) {
        std::memcpy(p, &v, 4);
    }

    void seal(uint8_t *p, unsigned n, unsigned pos) {
        p[pos] = 0;
        uint8_t sum = 0;
        for (unsigned i = 0; i < n; ++i)
            sum += p[i];
        p[pos] = static_cast<uint8_t>(-sum);
    }

    void firmware(unsigned n, bool x2) {
        std::memset(ram, 0, sizeof ram);
        auto *rsdp = ram, *root = ram + 128, *madt = ram + 4080;
        std::memcpy(rsdp, "RSD PTR ", 8);
        put(rsdp + 16, 0x8080);
        if (x2) {
            rsdp[15] = 2;
            put(rsdp + 20, 36);
            put(rsdp + 24, 0x8080);
        }
        seal(rsdp, 20, 8);
        if (x2)
            seal(rsdp, 36, 32);
        std::memcpy(root, x2 ? "XSDT" : "RSDT", 4);
        put(root + 4, x2 ? 44 : 40);
        put(root + 36, 0x8ff0);
        seal(root, x2 ? 44 : 40, 9);
        std::memcpy(madt, "APIC", 4);
        put(madt + 36, 0xfee00000);
        unsigned size = 44;
        for (unsigned i = 0; i < n; ++i) {
            auto *r = madt + size;
            const auto id = i ? 41 + i : bsp;
            r[0] = x2 ? 9 : 0;
            r[1] = x2 ? 16 : 8;
            if (x2)
                put(r + 4, id);
            else
                r[3] = id;
            put(r + (x2 ? 8 : 4), 1);
            size += r[1];
        }
        put(madt + 4, size);
        seal(madt, size, 9);
    }
}  // namespace

namespace krnl::page {
    svc &ref() noexcept {
        static svc pages;
        return pages;
    }

    ptr<> svc::view(krnl::mem::hpa physical) const noexcept {
        const auto pa = physical.value;
        if (pa == reinterpret_cast<uintptr_t>(desc))
            return ptr<>(pa);
        if (pa < 0x8000 || pa >= 0xa000)
            return {};
        return ptr<>(reinterpret_cast<uintptr_t>(ram) + (pa - 0x8000));
    }
}  // namespace krnl::page

namespace krnl::cpu {
    uint64_t svc::apic_base() const noexcept {
        return base;
    }

    uint32_t svc::boot_id(bool x2) const noexcept {
        assert(x2 == bool(base & 0x400));
        return bsp;
    }
}  // namespace krnl::cpu

int main() {
    using namespace krnl::cpu;
    svc cpu;
    syle_boot_info boot{};
    boot.magic = SYLE_BOOT_MAGIC;
    boot.version = SYLE_BOOT_VERSION;
    boot.size = sizeof boot;
    boot.boot_services_exited = boot.descriptor_version = 1;
    boot.memory_map = reinterpret_cast<uintptr_t>(desc);
    boot.memory_map_bytes = boot.descriptor_size = sizeof desc;
    boot.map_buffer = {boot.memory_map, sizeof desc};
    boot.acpi_rsdp = 0x8000;
    topology out{};
    auto reject = [&](topology_result expected) {
        auto before = out;
        assert(cpu.discover_topology(boot, out) == expected);
        assert(!std::memcmp(&out, &before, sizeof out));
    };
    reject(topology_result::apic_mode);
    for (unsigned mode = 0; mode < 2; ++mode) {
        base = mode ? 0xfee00d00 : 0xfee00900;
        bsp = mode ? 0x1234 : 7;
        for (unsigned n = 1; n <= HOST_AP_LIMIT + 3; ++n) {
            firmware(n, mode);
            assert(cpu.discover_topology(boot, out) == topology_result::ok);
            assert(out.bsp_id == bsp && out.x2apic == bool(mode) && out.enabled_count == n &&
                   out.lapic_base == 0xfee00000);
            for (unsigned i = 0; i < HOST_AP_LIMIT; ++i)
                assert(out.ap_ids[i] == (i < n - 1 ? 42 + i : 0));
        }
        base += 4096;
        reject(topology_result::acpi);
        base -= 4096;
        ram[4080 + 9] ^= 1;
        reject(topology_result::acpi);
        firmware(0, mode);
        reject(topology_result::acpi);
    }
    ram[4095] = 0x5a;
    ram[4096] = 0xa5;
    uint8_t bytes[2]{};
    assert(read_physical(boot, 0x8fff, bytes, 2));
    assert(!read_physical(boot, 0x9fff, bytes, 2) && !read_physical(boot, UINT64_MAX, bytes, 2) &&
           !read_physical(boot, 0x8000, bytes, 0));
    desc[4] |= 0x2000;
    assert(!read_physical(boot, 0x8000, bytes, 2));
    assert(bytes[0] == 0x5a && bytes[1] == 0xa5);
    std::puts("C++ topology RSDT/XSDT, MADT, capacity and boot-map bounds PASS");
}
