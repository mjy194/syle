#include "../../hvpp/mach/host_runtime.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>

namespace {
    using namespace syle;
    using namespace syle::mach::detail_rt;
    constexpr size_t page_size = 4096;
    constexpr unsigned count = 8;
    alignas(page_size) std::byte ram[count][page_size];
    bool page_used[count]{};
    uint64_t bad_view{}, blocked{};
    unsigned allocations_left = count;
    umach_kernel_runtime a{}, b{};
    uint64_t pages_a[6]{}, pages_b[2]{};
    uint32_t slot_map_a[6]{}, slot_map_b[2]{};
    uint64_t bitmap_a[1]{}, bitmap_b[1]{};
    unsigned flushes{};
}

namespace krnl::mem {
    page alloc() noexcept {
        if (!allocations_left) return {};
        for (unsigned i = 0; i < count; ++i) {
            if (page_used[i]) continue;
            --allocations_left;
            page_used[i] = true;
            std::memset(ram[i], 0xcc, page_size);
            return {hpa{(i + 1u) * page_size}, krnl::ptr<std::byte>{reinterpret_cast<uintptr_t>(ram[i])}};
        }
        return {};
    }
    krnl::ptr<std::byte> view(hpa pa) noexcept {
        if (pa.val == bad_view) return {};
        const auto i = pa.val / page_size - 1u;
        assert(i < count && page_used[i]);
        return krnl::ptr<std::byte>{reinterpret_cast<uintptr_t>(ram[i])};
    }
    bool free(hpa pa) noexcept {
        const auto i = pa.val / page_size - 1u;
        assert(i < count && page_used[i]);
        if (pa.val == blocked) return false;
        page_used[i] = false;
        return true;
    }
}

namespace syle::mach::detail_rt {
    void zero_page(void *p) noexcept { std::memset(p, 0, page_size); }
    bool krnl_broadcast_invept(void *ctx, uint16_t id, uint64_t root) noexcept {
        assert(ctx == &b && id == 2u && root == 0x201e);
        ++flushes;
        return true;
    }
}

int main() {
    a.guest_pages = pages_a;
    a.guest_slot_map = slot_map_a;
    a.guest_page_bitmap = bitmap_a;
    a.page_capacity = 6;
    b.index = 1;
    b.guest_pages = pages_b;
    b.guest_slot_map = slot_map_b;
    b.guest_page_bitmap = bitmap_b;
    b.page_capacity = 2;
    umach_kernel_runtime *const pool_slots[2]{&a, &b};
    const mem_pool_table table{pool_slots, 2u};
    const auto &ops = krnl_mem_backend_ops();
    const auto &service = krnl_mem_service();
    hv_phys_ext first{}, last{}, peer{}, failed{};
    assert(!ops.alloc(nullptr, 1u, page_size, 0, failed));
    assert(!ops.alloc(const_cast<mem_pool_table *>(&table), 0u, page_size, 0, failed));
    assert(!ops.alloc(const_cast<mem_pool_table *>(&table), 3u, page_size, 0, failed));
    assert(!ops.alloc(const_cast<mem_pool_table *>(&table), 2u, 3 * page_size, 0, failed));
    assert(ops.alloc(const_cast<mem_pool_table *>(&table), 1u, 3 * page_size, 0, first));
    assert(ops.alloc(const_cast<mem_pool_table *>(&table), 1u, 3 * page_size, 0, last));
    assert(ops.alloc(const_cast<mem_pool_table *>(&table), 2u, 2 * page_size, 0, peer));
    assert(!first.pages && first.page_at && first.page_ctx == &a && first.page_handle != 0);
    assert(!last.pages && last.page_at && last.page_ctx == &a && last.page_handle != 0);
    assert(!peer.pages && peer.page_at && peer.page_ctx == &b && peer.page_handle != 0);
    uint64_t hpa = 0;
    assert(first.resolve_page(0, hpa) && hpa == pages_a[0]);
    assert(last.resolve_page(0, hpa) && hpa == pages_a[3]);
    assert(peer.resolve_page(0, hpa) && hpa == pages_b[0]);
    for (auto &page : ram) for (auto byte : page) assert(byte == std::byte{});
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 0u, first) == free_rc::locked);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 3u, first) == free_rc::locked);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 2u, first) == free_rc::locked);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, peer) == free_rc::locked);
    hv_phys_ext bad_size = first;
    bad_size.size = page_size;
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, bad_size) == free_rc::locked);
    hv_phys_ext bad_handle = first;
    bad_handle.page_handle += 64u;
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, bad_handle) == free_rc::locked);
    hv_phys_ext oversized = first;
    oversized.size = 6 * page_size;
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, oversized) == free_rc::locked);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, first) == free_rc::ok && a.guest_pages_used == 3);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, first) == free_rc::locked);

    // A partial allocation in a non-tail hole retains only its failed pages.
    allocations_left = 2;
    blocked = 2 * page_size;
    assert(!ops.alloc(const_cast<mem_pool_table *>(&table), 1u, first.size, 0, failed) && !failed.page_at);
    assert(a.guest_grant_count == 2 && a.guest_pages_used == 4);
    assert(!pages_a[0] && pages_a[1] == blocked && pages_a[3] == 4 * page_size);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, {0, 2 * page_size, pages_a}) == free_rc::locked);
    assert(service.drain(&a) == -SYLE_GUEST_EQUARANTINED && service.drain(&b) == 0);
    assert(!ops.alloc(const_cast<mem_pool_table *>(&table), 1u, page_size, 0, failed));
    blocked = 0;
    assert(krnl_retry_guest_pages(a) && a.guest_grant_count == 1 && a.guest_pages_used == 3);

    // The allocation that fails to map must itself be retained on failed release.
    allocations_left = count;
    bad_view = blocked = 3 * page_size;
    assert(!ops.alloc(const_cast<mem_pool_table *>(&table), 1u, first.size, 0, failed) && pages_a[2] == blocked);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, last) == free_rc::ok && a.guest_pages_used == 1);
    bad_view = blocked = 0;
    assert(service.drain(&a) == 0 && !a.guest_pages_used && !a.guest_grant_count);
    allocations_left = count;
    assert(ops.alloc(const_cast<mem_pool_table *>(&table), 1u, 6 * page_size, 0, first));
    blocked = page_size;
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, first) == free_rc::retry);
    assert(krnl_retry_guest_pages(a) && pages_a[0] == blocked && a.guest_pages_used == 1);  // vmm::quota owns this retry.
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 2u, peer) == free_rc::ok);
    assert(ops.alloc(const_cast<mem_pool_table *>(&table), 2u, 2 * page_size, 0, peer) && pages_b[0] == 2 * page_size);
    blocked = 0;
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, first) == free_rc::ok && page_used[1] && page_used[2]);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 2u, peer) == free_rc::ok);

    // Middle grant quarantined on partial free while another active grant (g2) remains live:
    // - surviving active descriptors must remain stable across slot_map compaction;
    // - quarantined grant must reject resolve_page() while retaining explicit ownership;
    // - independently freed slots on both sides must be aggregated into a non-contiguous allocation;
    // - retrying the quarantined grant must not disturb surviving active grants;
    // - full 100% nominal capacity must recover across repeated cycles.
    allocations_left = count;
    hv_phys_ext g0{}, g1{}, g2{}, spanned{}, full{};
    assert(ops.alloc(const_cast<mem_pool_table *>(&table), 1u, 2 * page_size, 0, g0));
    assert(ops.alloc(const_cast<mem_pool_table *>(&table), 1u, 2 * page_size, 0, g1));
    assert(ops.alloc(const_cast<mem_pool_table *>(&table), 1u, 2 * page_size, 0, g2));
    uint64_t mid_pa = 0;
    uint64_t g2_orig[2]{};
    assert(g1.resolve_page(0, mid_pa) && mid_pa == pages_a[2]);
    assert(g2.resolve_page(0, g2_orig[0]) && g2.resolve_page(1, g2_orig[1]));
    // Free g0 cleanly (compacts slot_map); g1 and g2 must still resolve identically.
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, g0) == free_rc::ok);
    uint64_t check_pa = 0;
    assert(g1.resolve_page(0, check_pa) && check_pa == mid_pa);
    assert(g2.resolve_page(0, check_pa) && check_pa == g2_orig[0]);
    assert(g2.resolve_page(1, check_pa) && check_pa == g2_orig[1]);
    // Quarantine g1's first page while freeing its second page (compacts again while g2 stays live).
    blocked = mid_pa;
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, g1) == free_rc::retry);
    assert(a.guest_pages_used == 3 && a.guest_grant_count == 2 && pages_a[2] == mid_pa && !pages_a[3]);
    assert(!g1.resolve_page(0, check_pa));  // Quarantined grant is not active-resolvable.
    assert(g2.resolve_page(0, check_pa) && check_pa == g2_orig[0]);
    assert(g2.resolve_page(1, check_pa) && check_pa == g2_orig[1]);
    // 3 free slots remain ({0, 1, 3}) split across quarantined slot 2 while g2 occupies {4, 5}.
    allocations_left = count;
    assert(ops.alloc(const_cast<mem_pool_table *>(&table), 1u, 3 * page_size, 0, spanned));
    assert(a.guest_pages_used == 6 && a.guest_grant_count == 3);
    uint64_t spanned_orig[3]{};
    for (size_t i = 0; i < 3u; ++i) {
        assert(spanned.resolve_page(i, spanned_orig[i]) && spanned_orig[i] != 0 && spanned_orig[i] != mid_pa);
    }
    // Unblock and reap g1 while both g2 and spanned are still active: compaction must preserve both.
    blocked = 0;
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, g1) == free_rc::ok);
    assert(a.guest_pages_used == 5 && a.guest_grant_count == 2);
    assert(g2.resolve_page(0, check_pa) && check_pa == g2_orig[0]);
    assert(g2.resolve_page(1, check_pa) && check_pa == g2_orig[1]);
    for (size_t i = 0; i < 3u; ++i) {
        assert(spanned.resolve_page(i, check_pa) && check_pa == spanned_orig[i]);
    }
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, g2) == free_rc::ok);
    for (size_t i = 0; i < 3u; ++i) {
        assert(spanned.resolve_page(i, check_pa) && check_pa == spanned_orig[i]);
    }
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, spanned) == free_rc::ok);
    assert(a.guest_pages_used == 0 && a.guest_grant_count == 0);
    // Repeated full-capacity reuse cycles.
    for (unsigned round = 0; round < 3u; ++round) {
        allocations_left = count;
        assert(ops.alloc(const_cast<mem_pool_table *>(&table), 1u, 6 * page_size, 0, full));
        assert(a.guest_pages_used == 6 && a.guest_grant_count == 1);
        for (size_t i = 0; i < 6u; ++i) {
            assert(full.resolve_page(i, check_pa) && check_pa != 0);
        }
        assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, full) == free_rc::ok);
        assert(a.guest_pages_used == 0 && a.guest_grant_count == 0);
    }

    // Saved callbacks must bind explicitly to their owning runtime.
    const auto ca = krnl_stage2_control_ops(a);
    const auto cb = krnl_stage2_control_ops(b);
    a.running = true;
    a.hwcpu_count = 1;
    assert(!ca.quiescent(ca.ctx) && !ca.detached(ca.ctx));
    assert(cb.quiescent(cb.ctx) && cb.detached(cb.ctx));
    assert(cb.invalidate(cb.ctx, 0x201e) && flushes == 1);
    const auto ta = a.ept.tables(), tb = b.ept.tables();
    allocations_left = count;
    auto pa = ta.allocate(ta.ctx, 4, 0);
    assert(pa && ta.owns(ta.ctx, pa) && !tb.owns(tb.ctx, pa));
    bad_view = blocked = 2 * page_size;
    assert(!tb.allocate(tb.ctx, 4, 0) && b.ept.used == 1);
    assert(!cb.release_tables(cb.ctx) && !ca.release_tables(ca.ctx));
    bad_view = blocked = 0;
    assert(cb.release_tables(cb.ctx) && !b.ept.used && ta.owns(ta.ctx, pa));
    a.running = false;
    a.hwcpu_count = 0;
    assert(ca.release_tables(ca.ctx) && !a.ept.used);

    // stage2_pages::release() partial failure must compact quarantined pages to the
    // front and immediately reclaim freed slots for subsequent allocations.
    allocations_left = count;
    const uint64_t e0 = tb.allocate(tb.ctx, 4, 0);
    const uint64_t e1 = tb.allocate(tb.ctx, 3, 0);
    const uint64_t e2 = tb.allocate(tb.ctx, 2, 0);
    assert(e0 && e1 && e2 && b.ept.used == 3);
    blocked = e1;
    assert(!cb.release_tables(cb.ctx));
    assert(b.ept.used == 1 && b.ept.pages[0] == e1 && b.ept.pages[1] == 0 && b.ept.pages[2] == 0);
    assert(tb.owns(tb.ctx, e1) && !tb.owns(tb.ctx, e0) && !tb.owns(tb.ctx, e2));
    // Reallocate into the compacted slots immediately.
    allocations_left = count;
    const uint64_t e3 = tb.allocate(tb.ctx, 4, 0);
    assert(e3 && b.ept.used == 2 && b.ept.pages[0] == e1 && b.ept.pages[1] == e3);
    blocked = 0;
    assert(cb.release_tables(cb.ctx) && b.ept.used == 0);
    for (bool live : page_used) assert(!live);
    std::puts("Host RAM: two owners, non-contiguous cross-hole reuse, partial rollback, and EPT compaction PASS");
}
