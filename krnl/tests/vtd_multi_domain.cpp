#define SYLE_VTD_HOST_TEST
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sys/mman.h>

#include "../acpi/acpi.cpp"
#include "../mem/vtd_iommu.cpp"
#include "../mem/memory.cpp"

namespace {

    constexpr uint64_t kAcpiPhysBase = 0x100000u;
    constexpr size_t kAcpiMemSize = 8192u;
    alignas(4096) uint8_t g_acpi_ram[kAcpiMemSize]{};

    constexpr uint64_t kDrhdBase = 0xfed90000u;
    alignas(4096) uint32_t g_vtd_regs[1024]{};

    unsigned g_mmio_maps{};
    unsigned g_ccmd_global_inv{};
    unsigned g_ccmd_domain_inv{};
    uint16_t g_last_ccmd_did{};
    unsigned g_iotlb_global_inv{};
    unsigned g_iotlb_domain_inv{};
    uint16_t g_last_iotlb_did{};

    void put16(uint8_t *p, uint16_t v) noexcept { std::memcpy(p, &v, 2); }
    void put32(uint8_t *p, uint32_t v) noexcept { std::memcpy(p, &v, 4); }
    void put64(uint8_t *p, uint64_t v) noexcept { std::memcpy(p, &v, 8); }

    void seal_checksum(uint8_t *p, size_t len, size_t csum_off) noexcept {
        p[csum_off] = 0;
        uint8_t sum = 0;
        for (size_t i = 0; i < len; ++i)
            sum = static_cast<uint8_t>(sum + p[i]);
        p[csum_off] = static_cast<uint8_t>(0u - sum);
    }

    bool host_acpi_read(void *, uint64_t pa, void *dst, size_t len) noexcept {
        if (!dst || len == 0u || pa < kAcpiPhysBase || pa + len > kAcpiPhysBase + kAcpiMemSize)
            return false;
        std::memcpy(dst, g_acpi_ram + (pa - kAcpiPhysBase), len);
        return true;
    }

    void build_dmar_acpi() noexcept {
        std::memset(g_acpi_ram, 0, sizeof(g_acpi_ram));
        auto *rsdp = g_acpi_ram + 0x0000;
        auto *xsdt = g_acpi_ram + 0x0100;
        auto *dmar = g_acpi_ram + 0x0200;

        std::memcpy(rsdp, "RSD PTR ", 8);
        rsdp[15] = 2;
        put32(rsdp + 20, 36u);
        put64(rsdp + 24, kAcpiPhysBase + 0x0100u);
        seal_checksum(rsdp, 20u, 8u);
        seal_checksum(rsdp, 36u, 32u);

        std::memcpy(xsdt, "XSDT", 4);
        put32(xsdt + 4, 36u + 8u);
        put64(xsdt + 36u, kAcpiPhysBase + 0x0200u);
        seal_checksum(xsdt, 36u + 8u, 9u);

        // DMAR: header(48) + DRHD(16, INCLUDE_PCI_ALL, base=kDrhdBase)
        //                  + RMRR(32, bus=0, dev=5, fn=0)
        std::memcpy(dmar, "DMAR", 4);
        put32(dmar + 4, 48u + 16u + 32u);
        dmar[36] = 38u;
        put16(dmar + 48, 0u);   // DRHD
        put16(dmar + 50, 16u);
        dmar[52] = 1u;          // INCLUDE_PCI_ALL
        put16(dmar + 54, 0u);
        put64(dmar + 56, kDrhdBase);

        put16(dmar + 64, 1u);   // RMRR
        put16(dmar + 66, 32u);
        put16(dmar + 70, 0u);
        put64(dmar + 72, 0x10000u);
        put64(dmar + 80, 0x1ffffu);
        dmar[88] = 1u;          // PCI endpoint
        dmar[89] = 8u;
        dmar[92] = 0u;          // bus 0
        dmar[94] = 5u;          // dev 5
        dmar[95] = 0u;          // fn 0
        seal_checksum(dmar, 48u + 16u + 32u, 9u);

        assert(krnl::acpi::init_raw(kAcpiPhysBase, host_acpi_read, nullptr));
    }

    uint32_t mock_cfg_rd(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) noexcept {
        if (bus == 0u && fn == 0u && (dev == 1u || dev == 2u || dev == 3u || dev == 5u) && off == 0u)
            return 0x15338086u;
        return 0xffffffffu;
    }

    void mock_vtd_wr32(uint64_t base, uint32_t off, uint32_t val) noexcept {
        assert(base == kDrhdBase);
        if (off == VTD_GCMD) {
            uint32_t gsts = g_vtd_regs[VTD_GSTS / 4u];
            if (val & GSTS_RTP)
                gsts |= GSTS_RTP;
            if (val & GSTS_TE)
                gsts |= GSTS_TE;
            else
                gsts &= ~GSTS_TE;
            gsts &= ~GSTS_WBF;
            g_vtd_regs[VTD_GSTS / 4u] = gsts;
        }
    }

    void mock_vtd_wr64(uint64_t base, uint32_t off, uint64_t val) noexcept {
        assert(base == kDrhdBase);
        if (off == VTD_CCMD && (val & (UINT64_C(1) << 63))) {
            const uint64_t cirg = (val >> 61) & 3u;
            if (cirg == 1u) {
                ++g_ccmd_global_inv;
            } else if (cirg == 2u) {
                ++g_ccmd_domain_inv;
                g_last_ccmd_did = static_cast<uint16_t>(val & 0xffffu);
            }
            // Clear ICC bit (63) to simulate hardware completion.
            const uint64_t cleared = val & ~(UINT64_C(1) << 63);
            g_vtd_regs[VTD_CCMD / 4u] = static_cast<uint32_t>(cleared);
            g_vtd_regs[VTD_CCMD / 4u + 1u] = static_cast<uint32_t>(cleared >> 32);
        } else if (off == 0x108u && (val & (UINT64_C(1) << 63))) {
            const uint64_t iirg = (val >> 60) & 3u;
            if (iirg == 1u) {
                ++g_iotlb_global_inv;
            } else if (iirg == 2u) {
                ++g_iotlb_domain_inv;
                g_last_iotlb_did = static_cast<uint16_t>((val >> 32) & 0xffffu);
            }
            const uint64_t cleared = val & ~(UINT64_C(1) << 63);
            g_vtd_regs[0x108u / 4u] = static_cast<uint32_t>(cleared);
            g_vtd_regs[0x108u / 4u + 1u] = static_cast<uint32_t>(cleared >> 32);
        }
    }

}  // namespace

namespace krnl::diag::log {
    void text(const char *) noexcept {}
    void hex(uint64_t) noexcept {}
}  // namespace krnl::diag::log

namespace krnl::mem::pgt {
    krnl::ptr<std::byte> mmio(uint64_t pa, size_t bytes, cache) noexcept {
        assert(pa == kDrhdBase && bytes == 4096u);
        ++g_mmio_maps;
        return krnl::ptr<std::byte>(reinterpret_cast<uintptr_t>(g_vtd_regs));
    }
}  // namespace krnl::mem::pgt

int main() {
    // Set up host PMM pool.
    constexpr size_t kPoolPages = 64u;
    void *pool = mmap(nullptr, kPoolPages * 4096u, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    assert(pool != MAP_FAILED);
    const uint64_t pool_base = reinterpret_cast<uintptr_t>(pool);
    struct efi_desc {
        uint32_t type, pad;
        uint64_t base, virt, pages, attr;
    } map[] = {{7u, 0u, pool_base, 0u, kPoolPages, 8u}};
    syle_boot_info boot{};
    boot.magic = SYLE_BOOT_MAGIC;
    boot.version = SYLE_BOOT_VERSION;
    boot.size = sizeof(boot);
    boot.boot_services_exited = 1u;
    boot.descriptor_size = sizeof(map[0]);
    boot.descriptor_version = 1u;
    boot.memory_map = reinterpret_cast<uintptr_t>(map);
    boot.memory_map_bytes = sizeof(map);
    boot.map_buffer = {boot.memory_map, sizeof(map)};
    assert(krnl::mem::init(&boot));

    build_dmar_acpi();
    g_vtd_test_cfg_rd = mock_cfg_rd;
    g_vtd_test_wr32 = mock_vtd_wr32;
    g_vtd_test_wr64 = mock_vtd_wr64;

    // Configure synthetic VT-d registers: 4-level SLPT (CAP bit 10), IRO = 0x100 (ECAP[17:8]=0x10), PT (ECAP bit 6).
    std::memset(g_vtd_regs, 0, sizeof(g_vtd_regs));
    g_vtd_regs[VTD_VER / 4u] = 0x10u;
    g_vtd_regs[VTD_CAP / 4u] = 1u << 10;
    g_vtd_regs[VTD_ECAP / 4u] = (0x10u << 8) | (1u << 6);

    const krnl::mem::dma::bdf dev1{0u, 1u, 0u};
    const krnl::mem::dma::bdf dev2{0u, 2u, 0u};
    const krnl::mem::dma::bdf dev3_unauth{0u, 3u, 0u};
    const krnl::mem::dma::bdf dev5_rmrr{0u, 5u, 0u};

    // Runtime authorization: RMRR device must be rejected; unauthorized device rejected.
    assert(!krnl::mem::dma::authorize(dev5_rmrr));
    assert(!krnl::mem::dma::supported(dev1));
    assert(krnl::mem::dma::authorize(dev1));
    assert(krnl::mem::dma::authorize(dev2));
    assert(krnl::mem::dma::supported(dev1));
    assert(krnl::mem::dma::supported(dev2));
    assert(!krnl::mem::dma::supported(dev3_unauth));

    // Build two distinct 2 MiB DMA page lists (512 pages each).
    static uint64_t pages_d1[512]{};
    static uint64_t pages_d2[512]{};
    for (unsigned i = 0u; i < 512u; ++i) {
        pages_d1[i] = 0x200000u + static_cast<uint64_t>(i) * 4096u;
        pages_d2[i] = 0x400000u + static_cast<uint64_t>(i) * 4096u;
    }
    const krnl::mem::dma::range r1{0u, pages_d1, 512u};
    const krnl::mem::dma::range r2{0u, pages_d2, 512u};

    // Open domain 1 for dev1 (00:01.0) on DRHD 0xfed90000.
    krnl::mem::dma::dom d1{};
    assert(d1.open(&dev1, 1u, &r1, 1u));
    assert(d1.is_open() && d1.did() >= VTD_FIRST_DOMAIN_DID);
    assert(krnl::mem::dma::active());
    assert((g_vtd_regs[VTD_GSTS / 4u] & GSTS_TE) != 0u);
    const uint64_t used_after_d1 = krnl::mem::used();
    // 4 SLPT pages (pml4+pdpt+pd+pt) + 3 unit pages (root+ctx_pt+bus0_ctx) = 7 pages.
    assert(used_after_d1 == 7u);

    // Duplicate BDF conflict: a second domain cannot claim dev1 while d1 owns it.
    krnl::mem::dma::dom d_conflict{};
    assert(!d_conflict.open(&dev1, 1u, &r2, 1u));
    assert(!d_conflict.is_open());

    // Open domain 2 for dev2 (00:02.0) on the SAME DRHD 0xfed90000!
    krnl::mem::dma::dom d2{};
    assert(d2.open(&dev2, 1u, &r2, 1u));
    assert(d2.is_open() && d2.did() >= VTD_FIRST_DOMAIN_DID && d2.did() != d1.did());
    const uint64_t used_after_d2 = krnl::mem::used();
    // Reuses shared DRHD root/ctx_pt/bus0_ctx; only allocates 4 new SLPT pages for d2!
    assert(used_after_d2 == used_after_d1 + 4u);
    assert(g_mmio_maps == 1u);

    // Verify context table entries on bus 0:
    // - dev1 (devfn 0x08): points to d1's SLPT with d1.did()
    // - dev2 (devfn 0x10): points to d2's SLPT with d2.did()
    // - unassigned dev3 (devfn 0x18): retains passthrough DID 2
    const auto &unit = vtd.units[0];
    assert(unit.active_domains == 2u);
    const uint64_t *bus0_ctx = unit.buses[0].va;
    assert(bus0_ctx != nullptr);
    const uint64_t d1_ctx_lo = bus0_ctx[0x08u * 2u];
    const uint64_t d1_ctx_hi = bus0_ctx[0x08u * 2u + 1u];
    const uint64_t d2_ctx_lo = bus0_ctx[0x10u * 2u];
    const uint64_t d2_ctx_hi = bus0_ctx[0x10u * 2u + 1u];
    const uint64_t pt_ctx_lo = bus0_ctx[0x18u * 2u];
    const uint64_t pt_ctx_hi = bus0_ctx[0x18u * 2u + 1u];
    assert((d1_ctx_hi >> 8u) == d1.did());
    assert((d2_ctx_hi >> 8u) == d2.did());
    assert((d1_ctx_lo & ~UINT64_C(0xfff)) != (d2_ctx_lo & ~UINT64_C(0xfff)));
    assert(pt_ctx_lo == ((UINT64_C(2) << 2) | 1u) && (pt_ctx_hi >> 8u) == VTD_PASSTHROUGH_DID);

    // Domain-selective flush on d1 targets d1.did().
    const unsigned dom_inv_before = g_ccmd_domain_inv;
    assert(d1.flush(dev1.packed()));
    assert(g_ccmd_domain_inv == dom_inv_before + 1u && g_last_ccmd_did == d1.did());
    assert(g_last_iotlb_did == d1.did());

    // Close d1: must NOT disturb d2's context entry, d2's SLPT pages, or DRHD TE!
    const uint16_t d1_did = d1.did();
    assert(d1.close());
    assert(!d1.is_open());
    assert(krnl::mem::dma::active());
    assert(unit.active_domains == 1u);
    assert((g_vtd_regs[VTD_GSTS / 4u] & GSTS_TE) != 0u);
    assert(g_last_ccmd_did == d1_did && g_last_iotlb_did == d1_did);
    // d1's context entry restored to passthrough, d2's context entry UNCHANGED!
    assert(bus0_ctx[0x08u * 2u] == ((UINT64_C(2) << 2) | 1u));
    assert((bus0_ctx[0x08u * 2u + 1u] >> 8u) == VTD_PASSTHROUGH_DID);
    assert(bus0_ctx[0x10u * 2u] == d2_ctx_lo && bus0_ctx[0x10u * 2u + 1u] == d2_ctx_hi);
    // Only d1's 4 SLPT pages were freed; d2's 4 SLPT pages + 3 unit pages remain allocated.
    assert(krnl::mem::used() == 7u);
    assert(d2.flush(dev2.packed()));
    assert(g_last_ccmd_did == d2.did() && g_last_iotlb_did == d2.did());

    // Close d2: last domain on DRHD -> disables TE, restores root, frees all pages.
    assert(d2.close());
    assert(!d2.is_open());
    assert(!krnl::mem::dma::active());
    assert((g_vtd_regs[VTD_GSTS / 4u] & GSTS_TE) == 0u);
    assert(krnl::mem::used() == 0u);

    assert(krnl::mem::dma::revoke(dev1));
    assert(!krnl::mem::dma::supported(dev1));
    assert(munmap(pool, kPoolPages * 4096u) == 0);
    std::puts("PASS vtd_multi_domain: concurrent multi-BDF domains on shared DRHD, isolated flush/close, runtime auth");
    return 0;
}
