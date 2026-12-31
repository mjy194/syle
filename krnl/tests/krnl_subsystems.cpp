#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>
#include <thread>

#include "../../include/krnl/cpu.hpp"
#include "../../include/krnl/mem.hpp"
#include "../../include/krnl/dev.hpp"
#include "../../include/krnl/diag.hpp"
#include "../acpi/acpi.hpp"
#include "../cpu/internal.hpp"
#include "../devices/internal.hpp"
extern "C" {
#include "../../include/syle/host_interrupt.h"
void krnl_diag_register_boot_fb(void (*putc_fn)(char), void (*panic_style_fn)(void), void (*rebind_base_fn)(void *));
void console_putc(char);
}

namespace {
    // ---- Mock physical memory for ACPI & ECAM ----
    constexpr uint64_t kAcpiPhysBase = 0x100000u;
    constexpr size_t kAcpiMemSize = 16384u;
    alignas(4096) uint8_t g_acpi_ram[kAcpiMemSize]{};

    constexpr uint64_t kEcamPhysBase = 0xe0000000u;
    // 1 full PCI bus (32 devices * 8 functions * 4096 bytes = 1 MiB).
    constexpr size_t kEcamMemSize = 1u << 20u;
    alignas(4096) uint8_t g_ecam_ram[kEcamMemSize]{};

    // Host PMM backing pool (mapped in low 32-bit VA space).
    uint8_t *g_pmm_pool{};
    uint64_t g_pmm_base{};
    constexpr size_t kPmmPages = 16u;

    // Mock sink / checkpoint / debug / CPU / MMIO counters.
    unsigned g_chr_writes{};
    unsigned g_fb_writes{};
    unsigned g_early_console_writes{};
    unsigned g_ckpt_saves{};
    unsigned g_ckpt_flts{};
    unsigned g_dbg_stops{};
    unsigned g_mmio_map_calls{};
    unsigned g_irq_set_calls{};
    unsigned g_last_irq_vec{};
    void (*g_last_irq_fn)(void){};
    unsigned g_eoi_calls{};
    char g_last_chr[64]{};
    size_t g_last_chr_len{};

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

    void build_synthetic_acpi() noexcept {
        std::memset(g_acpi_ram, 0, sizeof(g_acpi_ram));
        // Layout inside g_acpi_ram (physical base = kAcpiPhysBase):
        //   0x0000: RSDP v2 (36 bytes)
        //   0x0100: XSDT (36 + 5*8 = 76 bytes)
        //   0x0200: MADT ("APIC", 44 + 8 = 52 bytes)
        //   0x0300: DMAR ("DMAR", 48 + DRHD(24) + RMRR(32) = 104 bytes)
        //   0x0400: MCFG ("MCFG", 44 + 16 = 60 bytes)
        //   0x0500: FADT ("FACP", 244 bytes)
        //   0x0700: HPET ("HPET", 56 bytes)
        auto *rsdp = g_acpi_ram + 0x0000;
        auto *xsdt = g_acpi_ram + 0x0100;
        auto *madt = g_acpi_ram + 0x0200;
        auto *dmar = g_acpi_ram + 0x0300;
        auto *mcfg = g_acpi_ram + 0x0400;
        auto *fadt = g_acpi_ram + 0x0500;
        auto *hpet = g_acpi_ram + 0x0700;

        // RSDP v2
        std::memcpy(rsdp, "RSD PTR ", 8);
        rsdp[15] = 2;  // revision 2
        put32(rsdp + 20, 36u);
        put64(rsdp + 24, kAcpiPhysBase + 0x0100u);
        seal_checksum(rsdp, 20u, 8u);
        seal_checksum(rsdp, 36u, 32u);

        // XSDT
        std::memcpy(xsdt, "XSDT", 4);
        put32(xsdt + 4, 36u + 5u * 8u);
        put64(xsdt + 36u + 0u * 8u, kAcpiPhysBase + 0x0200u);
        put64(xsdt + 36u + 1u * 8u, kAcpiPhysBase + 0x0300u);
        put64(xsdt + 36u + 2u * 8u, kAcpiPhysBase + 0x0400u);
        put64(xsdt + 36u + 3u * 8u, kAcpiPhysBase + 0x0500u);
        put64(xsdt + 36u + 4u * 8u, kAcpiPhysBase + 0x0700u);
        seal_checksum(xsdt, 36u + 5u * 8u, 9u);

        // MADT
        std::memcpy(madt, "APIC", 4);
        put32(madt + 4, 52u);
        put32(madt + 36, 0xfee00000u);
        madt[44] = 0;  // LAPIC entry
        madt[45] = 8;
        madt[47] = 0;  // APIC ID 0
        put32(madt + 48, 1u);  // enabled
        seal_checksum(madt, 52u, 9u);

        // DMAR: header(48) + DRHD(flags=INCLUDE_PCI_ALL, seg=0, base=0xfed90000, len=16)
        //                  + RMRR(seg=0, base=0x10000, limit=0x1ffff, scope: PCI endpoint bus=0, dev=2, fn=0, len=32)
        std::memcpy(dmar, "DMAR", 4);
        put32(dmar + 4, 48u + 16u + 32u);
        dmar[36] = 38u;  // HAW = 39 bits
        // DRHD at offset 48 (len 16)
        put16(dmar + 48, 0u);   // type = DRHD
        put16(dmar + 50, 16u);  // length
        dmar[52] = 1u;          // flags = INCLUDE_PCI_ALL
        put16(dmar + 54, 0u);   // segment 0
        put64(dmar + 56, 0xfed90000u);
        // RMRR at offset 64 (len 32)
        put16(dmar + 64, 1u);   // type = RMRR
        put16(dmar + 66, 32u);  // length = 24 + 8
        put16(dmar + 70, 0u);   // segment 0
        put64(dmar + 72, 0x10000u);
        put64(dmar + 80, 0x1ffffu);
        // Device scope at offset 88 (len 8): type=1 (PCI endpoint), len=8, start_bus=0, path=(dev=2, fn=0)
        dmar[88] = 1u;
        dmar[89] = 8u;
        dmar[92] = 0u;  // start_bus
        dmar[94] = 2u;  // dev = 2
        dmar[95] = 0u;  // fn = 0
        seal_checksum(dmar, 48u + 16u + 32u, 9u);

        // MCFG: header(44) + 1 allocation entry (seg=0, bus 0..20, base=kEcamPhysBase)
        std::memcpy(mcfg, "MCFG", 4);
        put32(mcfg + 4, 60u);
        put64(mcfg + 44, kEcamPhysBase);
        put16(mcfg + 52, 0u);  // segment 0
        mcfg[54] = 0u;         // start bus 0
        mcfg[55] = 20u;        // end bus 20
        seal_checksum(mcfg, 60u, 9u);

        // FADT
        std::memcpy(fadt, "FACP", 4);
        put32(fadt + 4, 244u);
        seal_checksum(fadt, 244u, 9u);

        // HPET (GAS at offset 40: space_id=0 (MMIO), address at offset 44 = 0xfed00000)
        std::memcpy(hpet, "HPET", 4);
        put32(hpet + 4, 56u);
        put64(hpet + 44, 0xfed00000u);
        seal_checksum(hpet, 56u, 9u);
    }

    bool host_acpi_read(void *, uint64_t pa, void *dst, size_t len) noexcept {
        if (!dst || len == 0u || pa < kAcpiPhysBase || pa + len > kAcpiPhysBase + kAcpiMemSize)
            return false;
        std::memcpy(dst, g_acpi_ram + (pa - kAcpiPhysBase), len);
        return true;
    }

    void test_acpi() {
        build_synthetic_acpi();

        // Corrupt RSDP checksum -> must reject.
        g_acpi_ram[8] ^= 0xffu;
        assert(!krnl::acpi::init_raw(kAcpiPhysBase, host_acpi_read, nullptr));
        assert(!krnl::acpi::ready());
        g_acpi_ram[8] ^= 0xffu;

        // Valid RSDP + XSDT -> caches all 5 tables.
        assert(krnl::acpi::init_raw(kAcpiPhysBase, host_acpi_read, nullptr));
        assert(krnl::acpi::ready());
        assert(krnl::acpi::madt().valid);
        assert(krnl::acpi::dmar().valid);
        assert(krnl::acpi::mcfg().valid);
        assert(krnl::acpi::fadt().valid);
        assert(krnl::acpi::hpet().valid);

        // ECAM base lookup.
        assert(krnl::acpi::ecam_base(0u, 0u) == kEcamPhysBase);
        assert(krnl::acpi::ecam_base(0u, 20u) == kEcamPhysBase + (20u << 20u));
        assert(krnl::acpi::ecam_base(0u, 21u) == 0u);
        assert(krnl::acpi::ecam_base(1u, 0u) == 0u);

        // RMRR match on (seg=0, bus=0, dev=2, fn=0), no match on (0,0,1,0).
        assert(krnl::acpi::has_rmrr(0u, 0u, 2u, 0u));
        assert(!krnl::acpi::has_rmrr(0u, 0u, 1u, 0u));
        assert(!krnl::acpi::has_rmrr(1u, 0u, 2u, 0u));

        // DRHD lookup returns 0xfed90000 for segment 0, 0 for segment 1.
        assert(krnl::acpi::find_drhd(0u, 0u, 1u, 0u, nullptr) == 0xfed90000u);
        assert(krnl::acpi::find_drhd(1u, 0u, 1u, 0u, nullptr) == 0u);

        std::puts("PASS krnl::acpi: RSDP/XSDT/MADT/DMAR/MCFG/FADT/HPET cache, checksums, RMRR, DRHD, ECAM");
    }

    void test_mem() {
        void *pool = mmap(nullptr, kPmmPages * 4096u, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
        assert(pool != MAP_FAILED);
        g_pmm_pool = static_cast<uint8_t *>(pool);
        g_pmm_base = reinterpret_cast<uintptr_t>(pool);

        struct efi_desc {
            uint32_t type, pad;
            uint64_t base, virt, pages, attr;
        } map[] = {{7u, 0u, g_pmm_base, 0u, kPmmPages, 8u}};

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
        const auto s0 = krnl::mem::info();
        assert(s0.usable == kPmmPages && s0.free == kPmmPages && s0.used == 0u);
        assert(krnl::mem::used() == 0u && krnl::mem::limit() >= g_pmm_base + kPmmPages * 4096u);

        // Allocate 6 pages, dirty them, free out-of-order (odds then evens), verify double-free rejected.
        krnl::mem::page pages[6]{};
        for (size_t i = 0; i < 6; ++i) {
            pages[i] = krnl::mem::alloc();
            assert(pages[i]);
            std::memset(pages[i].va.get(), static_cast<int>(0xA0u + i), 4096u);
        }
        assert(krnl::mem::used() == 6u && krnl::mem::info().free == kPmmPages - 6u);

        for (size_t i = 1; i < 6; i += 2) {
            const auto pa = pages[i].pa;
            assert(krnl::mem::free(pages[i]));
            assert(!pages[i]);
            assert(!krnl::mem::free(pa));  // double free rejected
        }
        assert(krnl::mem::used() == 3u);
        for (size_t i = 0; i < 6; i += 2)
            assert(krnl::mem::free(pages[i]));
        assert(krnl::mem::used() == 0u && krnl::mem::info().free == kPmmPages);

        // Re-allocate via alloc_zero() and verify every byte is zeroed.
        for (size_t i = 0; i < 6; ++i) {
            pages[i] = krnl::mem::alloc_zero();
            assert(pages[i]);
            const auto *b = reinterpret_cast<const uint8_t *>(pages[i].va.get());
            for (size_t j = 0; j < 4096u; ++j)
                assert(b[j] == 0u);
        }
        for (size_t i = 0; i < 6; ++i)
            assert(krnl::mem::free(pages[i]));
        assert(krnl::mem::used() == 0u && krnl::mem::info().free == kPmmPages);

        assert(munmap(pool, kPmmPages * 4096u) == 0);
        g_pmm_pool = nullptr;
        g_pmm_base = 0;
        std::puts("PASS krnl::mem: out-of-order alloc/free/reuse, double-free reject, alloc_zero");
    }

    void test_diag() {
        using namespace krnl::diag;
        g_chr_writes = 0u;
        g_fb_writes = 0u;
        g_last_chr_len = 0u;
        log::hooks h{};
        h.chr_putc = [](void *, char c) noexcept {
            ++g_chr_writes;
            if (g_last_chr_len < sizeof(g_last_chr))
                g_last_chr[g_last_chr_len++] = c;
        };
        h.fb_putc = [](void *, char) noexcept { ++g_fb_writes; };
        // Test early GOP console_putc fallback when fb_putc is unbound.
        krnl_diag_register_boot_fb(console_putc, nullptr, nullptr);
        g_early_console_writes = 0u;
        log::bind_sink({});
        log::set_sink(log::sink::both);
        log::text("go");
        assert(g_early_console_writes == 2u);
        log::set_sink(log::sink::fb);
        log::text("fb");
        assert(g_early_console_writes == 4u);
        log::set_sink(log::sink::chr);
        log::text("no");
        assert(g_early_console_writes == 4u);

        log::bind_sink(h);

        // Sink routing: both / chr / fb (bound fb_putc suppresses early console_putc).
        log::set_sink(log::sink::both);
        assert(log::get_sink() == log::sink::both);
        log::text("hello");
        assert(g_chr_writes == 5u && g_fb_writes == 5u && g_early_console_writes == 4u);
        assert(g_last_chr_len == 5u && std::memcmp(g_last_chr, "hello", 5u) == 0);

        g_last_chr_len = 0u;
        log::set_sink(log::sink::chr);
        log::text("chr");
        assert(g_chr_writes == 8u && g_fb_writes == 5u);
        assert(g_last_chr_len == 3u && std::memcmp(g_last_chr, "chr", 3u) == 0);

        log::set_sink(log::sink::fb);
        log::text("fb");
        assert(g_chr_writes == 8u && g_fb_writes == 7u);

        // Hex formatting
        g_last_chr_len = 0u;
        log::set_sink(log::sink::chr);
        log::hex(0x1234abcdULL);
        assert(g_last_chr_len == 19u && std::memcmp(g_last_chr, "0x000000001234abcd\n", 19u) == 0);

        // Ring buffer wrap-around test (> ring capacity)
        log::bind_sink({});
        const auto rv0 = log::ring();
        assert(rv0.cap >= 4096u);
        const size_t cap = rv0.cap;
        const uint64_t total_before = rv0.base_seq + rv0.len;
        char chunk[1024];
        const unsigned chunks = static_cast<unsigned>(cap / sizeof(chunk)) + 4u;
        for (unsigned i = 0; i < chunks; ++i) {
            std::memset(chunk, static_cast<int>('A' + (i % 26u)), sizeof(chunk));
            log::write(chunk, sizeof(chunk));
        }
        const auto rv1 = log::ring();
        assert(rv1.len == cap);
        assert(rv1.dropped == total_before + chunks * sizeof(chunk) - cap);
        assert(rv1.base_seq == rv1.dropped);

        static char out[262144]{};
        assert(cap <= sizeof(out));
        const size_t got = log::copy_ring(out, cap);
        assert(got == cap);
        const size_t total_written = chunks * sizeof(chunk);
        const size_t start_off = total_written - cap;
        for (size_t idx = 0; idx < cap; ++idx) {
            const size_t chunk_id = (start_off + idx) / sizeof(chunk);
            assert(out[idx] == static_cast<char>('A' + (chunk_id % 26u)));
        }

        // Checkpoint & debug stop hooks
        ckpt::bind([]() noexcept { ++g_ckpt_saves; return true; },
                   []() noexcept { ++g_ckpt_flts; return true; });
        assert(ckpt::save());
        assert(g_ckpt_saves == 1u);
        assert(ckpt::save_flt());
        assert(g_ckpt_flts == 1u);

        dbg::ctx dctx{};
        dctx.inspect = [](void *) noexcept { ++g_dbg_stops; };
        dbg::stop("test_stop", &dctx);
        assert(g_dbg_stops == 1u);

        std::puts("PASS krnl::diag: .bss ring wrap-around, base_seq/dropped, sink routing, ckpt, dbg::stop");
    }

    void test_dev_pci() {
        using namespace krnl::dev::pci;
        // ACPI is already initialized from test_acpi() with MCFG ECAM at kEcamPhysBase (bus 0..3)
        // and RMRR on (seg=0, bus=0, dev=2, fn=0).
        std::memset(g_ecam_ram, 0xff, sizeof(g_ecam_ram));

        // Populate synthetic Host Bridge at 00:00.0 (class=0x06/0x00 -> host_resv)
        auto *fn0 = g_ecam_ram + (0u * 8u + 0u) * 4096u;
        put16(fn0 + 0x00, 0x8086u);
        put16(fn0 + 0x02, 0x1237u);
        fn0[0x0b] = 0x06u;  // Bridge
        fn0[0x0e] = 0x00u;

        // Populate synthetic PCI device at 00:01.0 (NIC: vendor=0x8086, dev=0x1533, class=0x02/0x00/0x00)
        // with MSI (0x50), MSI-X (0x60), and PCIe (0x70) capabilities.
        auto *fn1 = g_ecam_ram + (1u * 8u + 0u) * 4096u;
        put16(fn1 + 0x00, 0x8086u);
        put16(fn1 + 0x02, 0x1533u);
        put16(fn1 + 0x04, 0x0007u);  // IO + Mem + BME enabled
        put16(fn1 + 0x06, 0x0010u);  // Status: Capabilities List present
        fn1[0x09] = 0x00u;           // prog_if
        fn1[0x0a] = 0x00u;           // subclass
        fn1[0x0b] = 0x02u;           // class = Network
        fn1[0x0e] = 0x00u;           // header type 0
        fn1[0x34] = 0x50u;           // Cap pointer -> MSI
        // MSI cap at 0x50 (next=0x60), MSI Enable bit set.
        fn1[0x50] = 0x05u;
        fn1[0x51] = 0x60u;
        put16(fn1 + 0x52, 0x0001u);
        // MSI-X cap at 0x60 (next=0x70), MSI-X Enable set, Function Mask clear.
        fn1[0x60] = 0x11u;
        fn1[0x61] = 0x70u;
        put16(fn1 + 0x62, 0x8003u);
        // PCIe cap at 0x70 (next=0x00), Device Status (+10 = 0x7a) Transactions Pending bit set.
        fn1[0x70] = 0x10u;
        fn1[0x71] = 0x00u;
        put16(fn1 + 0x7a, 0x0020u);

        // Populate synthetic PCI device at 00:02.0 (RMRR-covered!)
        auto *fn2 = g_ecam_ram + (2u * 8u + 0u) * 4096u;
        put16(fn2 + 0x00, 0x8086u);
        put16(fn2 + 0x02, 0x9999u);
        fn2[0x0b] = 0x02u;
        fn2[0x0e] = 0x00u;

        // Transparent ECAM read/write (no 0xCF8/0xCFC I/O!)
        assert(cfg_rd32({0u, 0u, 1u, 0u}, 0x00u) == 0x15338086u);
        cfg_wr16({0u, 0u, 1u, 0u}, 0x04u, 0x0407u);
        assert((cfg_rd32({0u, 0u, 1u, 0u}, 0x04u) & 0xffffu) == 0x0407u);

        // host_resv policy: 00:00.0 (bridge) & 00:02.0 (RMRR) -> reserved; 00:01.0 is clean -> not reserved.
        assert(host_resv({0u, 0u, 0u, 0u}));
        assert(host_resv({0u, 0u, 2u, 0u}));
        assert(!host_resv({0u, 0u, 1u, 0u}));

        // Scan bus 0: find our 3 synthetic functions and check host_resv flags.
        desc found[8]{};
        const size_t n = scan(found, 8u);
        assert(n == 3u);
        assert(found[0].loc.dev == 0u && found[0].vid == 0x8086u && found[0].did == 0x1237u && found[0].host_resv);
        assert(found[1].loc.dev == 1u && found[1].vid == 0x8086u && found[1].did == 0x1533u && !found[1].host_resv &&
               found[1].has_msi && found[1].has_msix);
        assert(found[2].loc.dev == 2u && found[2].vid == 0x8086u && found[2].did == 0x9999u && found[2].host_resv);

        // pci::fn::quiesce(polls): disables MSI/MSI-X, clears BME, polls PCIe Transactions Pending.
        fn dev_fn{};
        assert(dev_fn.acquire({0u, 0u, 1u, 0u}));
        assert(!dev_fn.quiesce(4u));  // Transactions Pending (0x0020) stayed set -> timeout
        assert((cfg_rd32({0u, 0u, 1u, 0u}, 0x04u) & 0xffffu) == 0x0402u);
        assert(((cfg_rd32({0u, 0u, 1u, 0u}, 0x50u) >> 16u) & 1u) == 0u);          // MSI disabled
        assert(((cfg_rd32({0u, 0u, 1u, 0u}, 0x60u) >> 16u) & 0xc000u) == 0x4000u);  // MSI-X masked & disabled
        put16(fn1 + 0x7a, 0x0000u);  // Clear Transactions Pending
        assert(dev_fn.quiesce(4u));
        assert(dev_fn.restore());
        assert((cfg_rd32({0u, 0u, 1u, 0u}, 0x04u) & 0xffffu) == 0x0407u);  // Restored saved command

        // ECAM cache cap (16): probing >16 buses must never call pgt::mmio more than 16 times.
        assert(g_mmio_map_calls == 1u);  // bus 0 cached
        for (uint8_t bus = 1u; bus < 16u; ++bus)
            (void)cfg_rd32({0u, bus, 0u, 0u}, 0x00u);
        assert(g_mmio_map_calls == 16u);
        // Re-reading cached buses does not remap.
        (void)cfg_rd32({0u, 0u, 1u, 0u}, 0x00u);
        (void)cfg_rd32({0u, 15u, 0u, 0u}, 0x00u);
        assert(g_mmio_map_calls == 16u);
        // Probing buses beyond cache capacity degrades safely without calling pgt::mmio again.
        for (uint8_t bus = 16u; bus <= 20u; ++bus)
            assert(cfg_rd32({0u, bus, 0u, 0u}, 0x00u) == 0xffffffffu);
        assert(g_mmio_map_calls == 16u);

        std::puts("PASS krnl::dev::pci: ECAM cfg_rd/wr, cache cap, RMRR host_resv, scan, fn::quiesce");
    }

    void test_dev_fb() {
        assert(!krnl::dev::fb::ready());

        syle_framebuffer raw{};
        raw.valid = 0u;
        krnl::dev::register_fb(raw);
        assert(!krnl::dev::fb::ready());

        raw.valid = 1u;
        raw.base = 0xd0000000u;
        raw.size = 1024u * 768u * 4u;
        raw.width = 1024u;
        raw.height = 768u;
        raw.stride = 1024u;
        raw.format = 1u;
        alignas(16) static std::byte fake_fb[64]{};
        krnl::dev::register_fb(raw, krnl::ptr<std::byte>(reinterpret_cast<uintptr_t>(fake_fb)));
        assert(krnl::dev::fb::ready());
        const auto info = krnl::dev::fb::get();
        assert(info.valid && info.va.get() == fake_fb && info.pa == raw.base && info.size == raw.size &&
               info.width == 1024u && info.height == 768u && info.stride == 1024u &&
               info.format == krnl::dev::fb::fmt::bgrx8);

        // Invalid stride (< width) clears framebuffer state.
        raw.stride = 512u;
        krnl::dev::register_fb(raw);
        assert(!krnl::dev::fb::ready());

        std::puts("PASS krnl::dev::fb: register_fb validation, ready/get");
    }

    void dummy_irq_stub() {}

    void test_cpu() {
        using namespace krnl::cpu;
        // irq::reg & irq::unreg must propagate nullptr to exceptions_set_irq.
        assert(!irq::reg(31u, dummy_irq_stub));
        assert(!irq::reg(40u, nullptr));
        assert(irq::reg(40u, dummy_irq_stub));
        assert(g_irq_set_calls == 1u && g_last_irq_vec == 40u && g_last_irq_fn == dummy_irq_stub);
        assert(irq::unreg(40u));
        assert(g_irq_set_calls == 2u && g_last_irq_vec == 40u && g_last_irq_fn == nullptr);
        assert(!irq::unreg(40u));
        assert(!irq::unreg(31u));

        // Single-core BSP APIC registration enables irq::eoi().
        irq::eoi();
        assert(g_eoi_calls == 0u);
        const uint32_t bsp_id = 7u;
        apic bsp_apic{};
        bsp_apic.x2apic = true;
        register_cores(1u, &bsp_id, nullptr, bsp_apic);
        assert(cnt() == 1u && bsp().on() && bsp().apic_id() == 7u);
        irq::eoi();
        assert(g_eoi_calls == 1u);

        // Concurrent first call to tmr::now_ns() and tmr::tsc_khz() (atomic lazy init).
        std::atomic<bool> go{false};
        constexpr unsigned kThreads = 4u;
        uint64_t observed_khz[kThreads]{};
        std::thread threads[kThreads];
        for (unsigned t = 0u; t < kThreads; ++t) {
            threads[t] = std::thread([&, t]() {
                while (!go.load(std::memory_order_acquire)) {}
                uint64_t prev = 0u;
                for (unsigned i = 0u; i < 256u; ++i) {
                    const uint64_t ns = tmr::now_ns();
                    assert(ns >= prev);
                    prev = ns;
                }
                observed_khz[t] = tmr::tsc_khz();
            });
        }
        go.store(true, std::memory_order_release);
        for (unsigned t = 0u; t < kThreads; ++t)
            threads[t].join();
        assert(observed_khz[0] > 0u);
        for (unsigned t = 1u; t < kThreads; ++t)
            assert(observed_khz[t] == observed_khz[0]);

        std::puts("PASS krnl::cpu: irq::reg/unreg, single-core BSP APIC EOI, atomic tmr init");
    }
}  // namespace

// ---- Platform stubs for host test harness ----
extern "C" {
    void *paging_phys_to_virt(uint64_t pa) {
        if (pa >= kAcpiPhysBase && pa < kAcpiPhysBase + kAcpiMemSize)
            return g_acpi_ram + (pa - kAcpiPhysBase);
        if (g_pmm_pool && pa >= g_pmm_base && pa < g_pmm_base + kPmmPages * 4096u)
            return g_pmm_pool + (pa - g_pmm_base);
        return reinterpret_cast<void *>(static_cast<uintptr_t>(pa));
    }

    void *paging_map_mmio(uint64_t pa, size_t bytes) {
        ++g_mmio_map_calls;
        if (pa >= kEcamPhysBase && pa + bytes <= kEcamPhysBase + 21u * kEcamMemSize)
            return g_ecam_ram;
        return nullptr;
    }

    void *paging_map_mmio_wc(uint64_t pa, size_t bytes) {
        return paging_map_mmio(pa, bytes);
    }

    bool host_log_checkpoint_named(const char *tag) {
        (void)tag;
        ++g_ckpt_saves;
        return true;
    }

    bool host_log_checkpoint_fault(const char *tag) {
        (void)tag;
        ++g_ckpt_flts;
        return true;
    }

    void panic(const char *msg) {
        std::fprintf(stderr, "unexpected panic: %s\n", msg ? msg : "(null)");
        std::abort();
    }

    // Minimal host console / input / block / CPU stubs so krnl TUs link cleanly in host test.
    void console_puts(const char *) {}
    void console_putc(char) { ++g_early_console_writes; }
    void console_set_sink(int) {}
    void host_console_set_sink(int) {}
    bool host_console_poll(uint8_t *) { return false; }
    bool host_i8042_poll_key(uint8_t *) { return false; }
    bool host_pointer_poll(int32_t *, int32_t *, uint8_t *) { return false; }
    bool host_block_bind(struct host_block_device *) { return false; }
    bool host_block_bind_disk(struct host_block_device *, unsigned) { return false; }
    bool host_block_read(struct host_block_device *, uint64_t, uint32_t, void *) { return false; }
    bool host_block_write(struct host_block_device *, uint64_t, uint32_t, const void *) { return false; }
    bool host_block_flush(struct host_block_device *) { return false; }
    void host_block_close(struct host_block_device *) {}
    void exceptions_set_irq(unsigned vector, void (*handler)(void)) {
        ++g_irq_set_calls;
        g_last_irq_vec = vector;
        g_last_irq_fn = handler;
    }
    volatile uint64_t *smp_cpu_vmx_fault_slot(void) { return nullptr; }
}

namespace krnl::cpu {
    uint32_t current_id() noexcept { return 0u; }
    bool ap_online(ap_ref) noexcept { return false; }
    bool apic_send(const apic &, uint32_t, uint32_t) noexcept { return false; }
    void apic_eoi(const apic &) noexcept { ++g_eoi_calls; }
    void set_bsp_local_apic(const apic &) noexcept {}
    bool drain_worker(ap_ref, unsigned) noexcept { return false; }
    bool worker_quarantined(ap_ref) noexcept { return false; }
    bool collect_retired(ap_ref, uint64_t, bool *) noexcept { return false; }
    uint64_t next_call_token(ap_ref) noexcept { return 1u; }
    bool read_ap_fault(ap_ref, ap_fault &) noexcept { return false; }
    bool request_bsp(uint64_t, unsigned) noexcept { return false; }
    bool bsp_work_quarantined() noexcept { return false; }
    uint64_t bsp_work_quarantined_token() noexcept { return 0u; }
    bool collect_bsp_retired(uint64_t, bool *) noexcept { return false; }
    bool worker_call::reserve(ap_ref, bool (*)(void *) noexcept, void *, uint64_t) noexcept { return false; }
    void worker_call::submit() noexcept {}
    bool worker_call::join(unsigned, bool &) noexcept { return false; }
    void worker_call::release() noexcept {}
}

namespace krnl::mem::pgt {
    uint64_t root() noexcept { return 0x1000u; }
    bool is_wb(hpa) noexcept { return true; }
    krnl::ptr<std::byte> mmio(uint64_t pa, size_t len, cache) noexcept {
        return krnl::ptr<std::byte>(reinterpret_cast<uintptr_t>(paging_map_mmio(pa, len)));
    }
    krnl::ptr<std::byte> fb() noexcept { return {}; }
    bool seal_code(hpa) noexcept { return true; }
}

namespace krnl::mem::dma {
    bool supported(bdf) noexcept { return false; }
}

int main() {
    test_acpi();
    test_cpu();
    test_mem();
    test_diag();
    test_dev_fb();
    test_dev_pci();
    std::puts("krnl_subsystems ALL PASS");
    return 0;
}
