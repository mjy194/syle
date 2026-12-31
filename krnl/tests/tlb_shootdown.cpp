#define PAGING_HOST_TEST
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <sys/mman.h>
#include <thread>
#include <vector>

#include "../cpu/internal.hpp"
#include "../paging/paging.cpp"

char __kernel_start[1], __text_end[1], __rodata_start[1], __rodata_end[1], __kernel_end[1];

namespace {
    std::atomic<unsigned> g_local_flushes{0u};
    std::atomic<unsigned> g_eoi_count{0u};
    std::atomic<unsigned> g_ipi_sent_count{0u};
    std::atomic<bool> g_drop_ap2_ipi{false};
    std::atomic<uint32_t> g_ap_pending_mask{0u};
    std::atomic<unsigned> g_ap_handled[4]{};
    std::atomic<bool> g_stop_aps{false};

    std::atomic<uint64_t> g_last_shootdown_va{0u};
    std::atomic<size_t> g_last_shootdown_pages{0u};
    std::atomic<unsigned> g_shootdown_calls{0u};
    std::atomic<uint32_t> g_shootdown_spins{0u};

    void *g_allocs[128]{};
    unsigned g_alloc_cnt{};

    bool shootdown_bridge(uint64_t va, size_t pages) noexcept {
        g_last_shootdown_va.store(va, std::memory_order_release);
        g_last_shootdown_pages.store(pages, std::memory_order_release);
        g_shootdown_calls.fetch_add(1u, std::memory_order_acq_rel);
        return krnl::cpu::tlb_shootdown(va, pages, g_shootdown_spins.load(std::memory_order_acquire));
    }
}  // namespace

int paging_test_context(void) { return 1; }
void paging_test_flush(void) { g_local_flushes.fetch_add(1u, std::memory_order_relaxed); }
uint64_t paging_test_cr3(void) { return root; }
uint64_t paging_test_cr4(void) { return 0; }
uint64_t paging_test_pat(void) { return 6; }

extern "C" {
    void panic(const char *s) {
        std::fprintf(stderr, "unexpected panic: %s\n", s ? s : "(null)");
        std::abort();
    }
    void exceptions_set_irq(unsigned, void (*)(void)) {}
    volatile uint64_t *smp_cpu_vmx_fault_slot(void) { return nullptr; }
}

namespace krnl::mem {
    uint64_t limit() noexcept { return UINT64_C(1) << 47; }
    page alloc_below(uint64_t lim) noexcept {
        assert(g_alloc_cnt < 128u);
        void *p = mmap(nullptr, 4096u, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
        assert(p != MAP_FAILED && reinterpret_cast<uintptr_t>(p) < lim);
        g_allocs[g_alloc_cnt++] = p;
        const auto pa = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p));
        return {hpa{pa}, krnl::ptr<std::byte>(reinterpret_cast<uintptr_t>(p))};
    }
    page alloc() noexcept { return alloc_below(limit()); }
}  // namespace krnl::mem

namespace krnl::cpu {
    uint32_t current_id() noexcept { return 10u; }  // BSP APIC ID = 10
    bool ap_online(ap_ref ref) noexcept { return static_cast<bool>(ref); }
    bool apic_send(const apic &, uint32_t target, uint32_t command) noexcept {
        assert(command == kTlbShootdownVector);
        g_ipi_sent_count.fetch_add(1u, std::memory_order_acq_rel);
        // APIC IDs: BSP=10, AP1=11, AP2=12, AP3=13
        assert(target >= 11u && target <= 13u);
        const uint32_t ap_idx = target - 10u;  // 1..3
        if (ap_idx == 2u && g_drop_ap2_ipi.load(std::memory_order_acquire))
            return true;  // Simulate lost/stalled AP2 that never acks
        g_ap_pending_mask.fetch_or(1u << ap_idx, std::memory_order_release);
        return true;
    }
    void apic_eoi(const apic &) noexcept { g_eoi_count.fetch_add(1u, std::memory_order_acq_rel); }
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
    bool worker_call::reserve(ap_ref, bool (*)(void *) noexcept, void *, uint64_t) noexcept { return false; }
    void worker_call::submit() noexcept {}
    bool worker_call::join(unsigned, bool &) noexcept { return false; }
    void worker_call::release() noexcept {}
}  // namespace krnl::cpu

int main() {
    root = new_table();
    g_paging_test_shootdown = shootdown_bridge;

    // Register 4 online cores: BSP(APIC 10) + 3 APs(APIC 11, 12, 13).
    const uint32_t apic_ids[4] = {10u, 11u, 12u, 13u};
    const krnl::cpu::ap_ref ap_refs[3] = {krnl::cpu::ap_ref{0u}, krnl::cpu::ap_ref{1u}, krnl::cpu::ap_ref{2u}};
    krnl::cpu::apic bsp_apic{};
    bsp_apic.x2apic = true;
    krnl::cpu::register_cores(4u, apic_ids, ap_refs, bsp_apic, 4u);

    // Spawn 3 simulated AP threads listening for vector 0x41 TLB shootdown IPIs.
    std::vector<std::thread> ap_threads;
    for (uint32_t ap = 1u; ap <= 3u; ++ap) {
        ap_threads.emplace_back([ap]() {
            const uint32_t bit = 1u << ap;
            while (!g_stop_aps.load(std::memory_order_acquire)) {
                if ((g_ap_pending_mask.load(std::memory_order_acquire) & bit) != 0u) {
                    g_ap_pending_mask.fetch_and(~bit, std::memory_order_acq_rel);
                    g_ap_handled[ap].fetch_add(1u, std::memory_order_acq_rel);
                    krnl::cpu::handle_tlb_shootdown_ipi();
                } else {
                    std::this_thread::yield();
                }
            }
        });
    }

    // 1. Before ap_start_attempted: seal_code and mmio do NOT broadcast cross-core IPIs.
    const uint64_t code_pa = 0x802000u;
    *leaf(code_pa, 1) = code_pa | 3u | NX;
    assert(krnl::mem::pgt::seal_code(krnl::mem::hpa{code_pa}));
    assert(g_shootdown_calls.load() == 0u && g_ipi_sent_count.load() == 0u);

    // 2. Enable multi-core online flag (ap_start_attempted = true).
    krnl::mem::pgt::note_ap_start();
    assert(krnl::mem::pgt::ap_start_attempted());

    // 2a. seal_code() broadcasts full shootdown to all 3 online APs and waits for completion.
    const uint64_t code_pa2 = 0x804000u;
    *leaf(code_pa2, 1) = code_pa2 | 3u | NX;
    assert(krnl::mem::pgt::seal_code(krnl::mem::hpa{code_pa2}));
    assert(g_shootdown_calls.load() == 1u);
    assert(g_last_shootdown_va.load() == 0u && g_last_shootdown_pages.load() == 0u);
    assert(g_ipi_sent_count.load() == 3u);
    assert(g_eoi_count.load() == 3u);
    assert(g_ap_handled[1].load() == 1u && g_ap_handled[2].load() == 1u && g_ap_handled[3].load() == 1u);

    // 2b. mmio() broadcasts range shootdown (2 pages) to all 3 online APs and waits for completion.
    const auto mapped = krnl::mem::pgt::mmio(UINT64_C(0x140000000), 2u * PAGE, krnl::mem::pgt::cache::uc);
    assert(mapped);
    assert(g_shootdown_calls.load() == 2u);
    assert(g_last_shootdown_va.load() == reinterpret_cast<uintptr_t>(mapped.get()));
    assert(g_last_shootdown_pages.load() == 2u);
    assert(g_ipi_sent_count.load() == 6u);
    assert(g_eoi_count.load() == 6u);
    assert(g_ap_handled[1].load() == 2u && g_ap_handled[2].load() == 2u && g_ap_handled[3].load() == 2u);

    // 3. Timeout fail-closed: simulate stalled AP2 dropping IPI.
    g_drop_ap2_ipi.store(true, std::memory_order_release);
    g_shootdown_spins.store(2000u, std::memory_order_release);

    // 3a. seal_code() must return false on shootdown timeout.
    const uint64_t code_pa3 = 0x806000u;
    *leaf(code_pa3, 1) = code_pa3 | 3u | NX;
    assert(!krnl::mem::pgt::seal_code(krnl::mem::hpa{code_pa3}));

    // 3b. mmio() must return null pointer fail-closed on shootdown timeout.
    const auto failed_mmio = krnl::mem::pgt::mmio(UINT64_C(0x150000000), PAGE, krnl::mem::pgt::cache::uc);
    assert(!failed_mmio);

    // 4. Recovery after AP2 resumes acknowledging IPIs.
    g_drop_ap2_ipi.store(false, std::memory_order_release);
    g_shootdown_spins.store(0u, std::memory_order_release);
    assert(krnl::mem::pgt::mmio(UINT64_C(0x160000000), PAGE, krnl::mem::pgt::cache::wc));

    g_stop_aps.store(true, std::memory_order_release);
    for (auto &th : ap_threads)
        th.join();
    for (unsigned i = 0u; i < g_alloc_cnt; ++i)
        assert(munmap(g_allocs[i], 4096u) == 0);

    std::puts("PASS tlb_shootdown: multi-core IPI broadcast, ack wait, seal_code + mmio integration, timeout fail-closed");
    return 0;
}
