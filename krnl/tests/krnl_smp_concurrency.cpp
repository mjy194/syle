#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>
#include <thread>
#include <vector>

#include "../../include/krnl/cpu.hpp"
#include "../../include/krnl/dev.hpp"
#include "../../include/krnl/diag.hpp"
#include "../../include/krnl/mem.hpp"
#include "../acpi/acpi.hpp"
#include "../cpu/internal.hpp"

extern "C" {
void krnl_diag_enter_panic_mode(void);
}

namespace {

    constexpr size_t kPmmPages = 256u;
    uint8_t *g_pmm_pool{};
    uint64_t g_pmm_base{};
    std::atomic<uint8_t> g_page_owned[kPmmPages]{};

    constexpr uint64_t kAcpiPhysBase = 0x100000u;
    constexpr size_t kAcpiMemSize = 8192u;
    alignas(4096) uint8_t g_acpi_ram[kAcpiMemSize]{};

    constexpr uint64_t kEcamPhysBase = 0xe0000000u;
    constexpr size_t kEcamMemSize = 1u << 20u;
    alignas(4096) uint8_t g_ecam_ram[kEcamMemSize]{};

    std::atomic<unsigned> g_mmio_map_calls{0u};
    std::atomic<unsigned> g_irq_set_calls{0u};
    std::atomic<unsigned> g_worker_submits{0u};
    std::atomic<unsigned> g_worker_joins{0u};
    std::atomic<bool> g_worker_busy{false};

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

    void init_synthetic_mcfg() noexcept {
        std::memset(g_acpi_ram, 0, sizeof(g_acpi_ram));
        auto *rsdp = g_acpi_ram + 0x0000;
        auto *xsdt = g_acpi_ram + 0x0100;
        auto *mcfg = g_acpi_ram + 0x0200;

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

        std::memcpy(mcfg, "MCFG", 4);
        put32(mcfg + 4, 60u);
        put64(mcfg + 44, kEcamPhysBase);
        put16(mcfg + 52, 0u);
        mcfg[54] = 0u;
        mcfg[55] = 15u;
        seal_checksum(mcfg, 60u, 9u);

        assert(krnl::acpi::init_raw(kAcpiPhysBase, host_acpi_read, nullptr));
    }

    void test_pmm_concurrency() {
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
        assert(krnl::mem::info().free == kPmmPages);

        constexpr unsigned kThreads = 8u;
        constexpr unsigned kIters = 200u;
        std::atomic<bool> go{false};
        std::vector<std::thread> threads;
        for (unsigned t = 0u; t < kThreads; ++t) {
            threads.emplace_back([&, t]() {
                while (!go.load(std::memory_order_acquire)) {}
                for (unsigned iter = 0u; iter < kIters; ++iter) {
                    krnl::mem::page held[8]{};
                    unsigned held_cnt = 0u;
                    for (unsigned k = 0u; k < 8u; ++k) {
                        auto p = ((iter + k) & 1u) ? krnl::mem::alloc_zero() : krnl::mem::alloc();
                        if (!p)
                            continue;
                        const size_t idx = static_cast<size_t>((p.pa.val - g_pmm_base) / 4096u);
                        assert(idx < kPmmPages);
                        // Verify exclusive ownership (no overlapping allocation).
                        const uint8_t prev = g_page_owned[idx].exchange(1u, std::memory_order_acq_rel);
                        assert(prev == 0u);
                        if (((iter + k) & 1u) != 0u) {
                            const auto *b = reinterpret_cast<const uint8_t *>(p.va.get());
                            assert(b[0] == 0u && b[4095] == 0u);
                        }
                        std::memset(p.va.get(), static_cast<int>(0x10u + t), 64u);
                        held[held_cnt++] = p;
                    }
                    const auto st = krnl::mem::info();
                    assert(st.free + st.used == st.usable);
                    (void)krnl::mem::used();
                    for (unsigned k = 0u; k < held_cnt; ++k) {
                        const size_t idx = static_cast<size_t>((held[k].pa.val - g_pmm_base) / 4096u);
                        const uint8_t prev = g_page_owned[idx].exchange(0u, std::memory_order_acq_rel);
                        assert(prev == 1u);
                        assert(krnl::mem::free(held[k]));
                    }
                }
            });
        }
        go.store(true, std::memory_order_release);
        for (auto &th : threads)
            th.join();

        const auto st = krnl::mem::info();
        assert(st.used == 0u && st.free == kPmmPages);
        assert(munmap(pool, kPmmPages * 4096u) == 0);
        std::puts("PASS concurrency::pmm: 8-thread alloc/alloc_zero/free/info without overlap or corruption");
    }

    // Verify diag::log messages are never byte-interleaved under multi-thread contention.
    struct sink_checker final {
        char line[64]{};
        size_t pos{};
        unsigned complete_lines{};
    };
    sink_checker g_sink_chk{};

    void test_diag_concurrency() {
        using namespace krnl::diag;
        g_sink_chk = {};
        log::hooks h{};
        h.ctx = &g_sink_chk;
        h.chr_putc = [](void *ctx, char c) noexcept {
            auto *chk = static_cast<sink_checker *>(ctx);
            if (c == '\n') {
                // Every line must be either "[T#:MSG]\n" (length 8) or "0x...\n" (length 18).
                assert(chk->pos == 8u || chk->pos == 18u);
                if (chk->pos == 8u) {
                    assert(chk->line[0] == '[' && chk->line[1] == 'T' && chk->line[3] == ':' &&
                           chk->line[4] == 'M' && chk->line[5] == 'S' && chk->line[6] == 'G' &&
                           chk->line[7] == ']');
                } else {
                    assert(chk->line[0] == '0' && chk->line[1] == 'x');
                }
                ++chk->complete_lines;
                chk->pos = 0u;
            } else {
                assert(chk->pos < sizeof(chk->line));
                chk->line[chk->pos++] = c;
            }
        };
        log::bind_sink(h);
        log::set_sink(log::sink::chr);

        constexpr unsigned kThreads = 8u;
        constexpr unsigned kIters = 100u;
        std::atomic<bool> go{false};
        std::vector<std::thread> threads;
        for (unsigned t = 0u; t < kThreads; ++t) {
            threads.emplace_back([&, t]() {
                char msg[10] = {'[', 'T', static_cast<char>('0' + t), ':', 'M', 'S', 'G', ']', '\n', '\0'};
                char snap[128]{};
                while (!go.load(std::memory_order_acquire)) {}
                for (unsigned i = 0u; i < kIters; ++i) {
                    log::text(msg);
                    log::hex(static_cast<uint64_t>(t) << 32u | i);
                    (void)log::copy_ring(snap, sizeof(snap));
                    (void)log::ring();
                }
            });
        }
        go.store(true, std::memory_order_release);
        for (auto &th : threads)
            th.join();

        assert(g_sink_chk.pos == 0u);
        assert(g_sink_chk.complete_lines == kThreads * kIters * 2u);

        // Verify panic bypass mode emits cleanly.
        log::bind_sink({});
        krnl_diag_enter_panic_mode();
        log::text("PANIC_BYPASS_OK\n");
        char tail[32]{};
        const size_t n = log::copy_ring(tail, 16u);
        assert(n == 16u && std::memcmp(tail, "PANIC_BYPASS_OK\n", 16u) == 0);
        std::puts("PASS concurrency::diag: 8-thread log/hex/copy_ring non-interleaved + panic bypass");
    }

    void test_ecam_concurrency() {
        init_synthetic_mcfg();
        std::memset(g_ecam_ram, 0xff, sizeof(g_ecam_ram));
        put16(g_ecam_ram + 0x00, 0x8086u);
        put16(g_ecam_ram + 0x02, 0x1533u);

        g_mmio_map_calls.store(0u, std::memory_order_relaxed);
        constexpr unsigned kThreads = 8u;
        std::atomic<bool> go{false};
        std::vector<std::thread> threads;
        for (unsigned t = 0u; t < kThreads; ++t) {
            threads.emplace_back([&]() {
                while (!go.load(std::memory_order_acquire)) {}
                for (unsigned round = 0u; round < 32u; ++round) {
                    for (uint8_t bus = 0u; bus < 16u; ++bus) {
                        const uint32_t v = krnl::dev::pci::cfg_rd32({0u, bus, 0u, 0u}, 0x00u);
                        assert(v == 0x15338086u);
                    }
                }
            });
        }
        go.store(true, std::memory_order_release);
        for (auto &th : threads)
            th.join();

        // Double-checked locking guarantees each of the 16 buses is mapped at most once!
        assert(g_mmio_map_calls.load(std::memory_order_acquire) == 16u);
        std::puts("PASS concurrency::pci_ecam: 8-thread double-checked ECAM cache mapped exactly 16 buses");
    }

    void stub_a() {}
    void stub_b() {}
    bool dummy_task(void *) noexcept { return true; }

    void test_cpu_concurrency() {
        using namespace krnl::cpu;
        // Reserved TLB shootdown vector (0x41) must be rejected by irq::reg/unreg.
        assert(!irq::reg(kTlbShootdownVector, stub_a));
        assert(!irq::unreg(kTlbShootdownVector));

        // Register 2 cores (BSP + 1 online AP) to stress disp()/join() atomic async_active.
        const uint32_t ids[2] = {0u, 1u};
        const ap_ref aps[1] = {ap_ref{0u}};
        apic bsp_apic{};
        bsp_apic.x2apic = true;
        register_cores(2u, ids, aps, bsp_apic, 2u);

        constexpr unsigned kThreads = 8u;
        constexpr unsigned kIters = 200u;
        std::atomic<bool> go{false};
        std::atomic<unsigned> disp_ok{0u};
        std::atomic<unsigned> join_ok{0u};
        std::vector<std::thread> threads;

        for (unsigned t = 0u; t < kThreads; ++t) {
            threads.emplace_back([&, t]() {
                while (!go.load(std::memory_order_acquire)) {}
                for (unsigned i = 0u; i < kIters; ++i) {
                    const uint8_t vec = static_cast<uint8_t>(0x50u + (i % 16u));
                    (void)irq::reg(vec, (t & 1u) ? stub_a : stub_b);
                    (void)irq::unreg(vec);

                    const auto st = at(1u).disp(dummy_task, nullptr, i + 1u);
                    if (st == call_sts::ok)
                        disp_ok.fetch_add(1u, std::memory_order_relaxed);
                    bool res = false;
                    if (at(1u).join(res, 100u) == call_sts::ok) {
                        assert(res);
                        join_ok.fetch_add(1u, std::memory_order_relaxed);
                    }
                }
            });
        }
        go.store(true, std::memory_order_release);
        for (auto &th : threads)
            th.join();

        // Drain any final in-flight async call.
        bool res = false;
        if (at(1u).join(res, 100u) == call_sts::ok) {
            assert(res);
            join_ok.fetch_add(1u, std::memory_order_relaxed);
        }
        assert(disp_ok.load() > 0u);
        assert(disp_ok.load() == join_ok.load());
        std::puts("PASS concurrency::cpu: 8-thread irq::reg/unreg + atomic disp()/join() async_active");
    }

}  // namespace

extern "C" {
    void panic(const char *msg) {
        std::fprintf(stderr, "unexpected panic: %s\n", msg ? msg : "(null)");
        std::abort();
    }
    void exceptions_set_irq(unsigned, void (*)(void)) {
        g_irq_set_calls.fetch_add(1u, std::memory_order_relaxed);
    }
    volatile uint64_t *smp_cpu_vmx_fault_slot(void) { return nullptr; }
}

namespace krnl::cpu {
    uint32_t current_id() noexcept { return 0u; }
    bool ap_online(ap_ref ref) noexcept { return static_cast<bool>(ref); }
    bool apic_send(const apic &, uint32_t, uint32_t) noexcept { return true; }
    void apic_eoi(const apic &) noexcept {}
    bool drain_worker(ap_ref, unsigned) noexcept { return true; }
    uint64_t next_call_token(ap_ref) noexcept { return 1u; }
    bool worker_quarantined(ap_ref) noexcept { return false; }
    bool collect_retired(ap_ref, uint64_t, bool *) noexcept { return false; }
    bool read_ap_fault(ap_ref, ap_fault &) noexcept { return false; }
    bool request_bsp(uint64_t, unsigned) noexcept { return false; }
    bool bsp_work_quarantined() noexcept { return false; }
    uint64_t bsp_work_quarantined_token() noexcept { return 0u; }
    bool collect_bsp_retired(uint64_t, bool *) noexcept { return false; }
    void set_bsp_local_apic(const apic &) noexcept {}
    bool worker_call::reserve(ap_ref target, bool (*)(void *) noexcept, void *, uint64_t) noexcept {
        bool expected = false;
        if (!g_worker_busy.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
            return false;
        _target = target;
        return true;
    }
    void worker_call::submit() noexcept {
        g_worker_submits.fetch_add(1u, std::memory_order_release);
    }
    bool worker_call::join(unsigned, bool &result) noexcept {
        result = true;
        g_worker_joins.fetch_add(1u, std::memory_order_acq_rel);
        return true;
    }
    void worker_call::release() noexcept {
        _target = {};
        g_worker_busy.store(false, std::memory_order_release);
    }
}  // namespace krnl::cpu

namespace krnl::mem::pgt {
    uint64_t root() noexcept { return 0x1000u; }
    bool is_wb(hpa) noexcept { return true; }
    krnl::ptr<std::byte> mmio(uint64_t pa, size_t len, cache) noexcept {
        g_mmio_map_calls.fetch_add(1u, std::memory_order_acq_rel);
        if (pa >= kEcamPhysBase && pa + len <= kEcamPhysBase + 16u * kEcamMemSize)
            return krnl::ptr<std::byte>(reinterpret_cast<uintptr_t>(g_ecam_ram));
        return {};
    }
    krnl::ptr<std::byte> fb() noexcept { return {}; }
    bool seal_code(hpa) noexcept { return true; }
}  // namespace krnl::mem::pgt

namespace krnl::mem::dma {
    bool supported(bdf) noexcept { return false; }
}  // namespace krnl::mem::dma

int main() {
    test_pmm_concurrency();
    test_diag_concurrency();
    test_ecam_concurrency();
    test_cpu_concurrency();
    std::puts("krnl_smp_concurrency ALL PASS");
    return 0;
}
