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
    umach_kernel_runtime *selected = &a;
    uint64_t pages_a[6]{}, pages_b[2]{};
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
    umach_kernel_runtime &runtime() noexcept { return *selected; }
    void zero_page(void *p) noexcept { std::memset(p, 0, page_size); }
    bool krnl_broadcast_invept(void *ctx, uint16_t id, uint64_t root) noexcept {
        assert(ctx == &b && id == 2u && root == 0x201e);
        ++flushes;
        return true;
    }
}

int main() {
    a.guest_pages = pages_a;
    a.page_capacity = 6;
    b.index = 1;
    b.guest_pages = pages_b;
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
    assert(first.pages == pages_a && last.pages == pages_a + 3 && peer.pages == pages_b);
    for (auto &page : ram) for (auto byte : page) assert(byte == std::byte{});
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 0u, first) == free_rc::locked);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 3u, first) == free_rc::locked);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 2u, first) == free_rc::locked);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, peer) == free_rc::locked);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, {0, page_size, first.pages}) == free_rc::locked);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, {0, first.size, first.pages + 1}) == free_rc::locked);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, {0, 6 * page_size, first.pages}) == free_rc::locked);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, first) == free_rc::ok && a.guest_pages_used == 6);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, first) == free_rc::locked);

    // A partial allocation in a non-tail hole retains only its failed pages.
    allocations_left = 2;
    blocked = 2 * page_size;
    assert(!ops.alloc(const_cast<mem_pool_table *>(&table), 1u, first.size, 0, failed) && !failed.pages);
    assert(a.guest_page_span_count == 2 && a.guest_page_spans[0].rollback);
    assert(!pages_a[0] && pages_a[1] == blocked && pages_a[3] == 4 * page_size);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, {0, 2 * page_size, pages_a}) == free_rc::locked);
    assert(service.drain(&a) == -SYLE_HV_EQUARANTINED && service.drain(&b) == 0);
    assert(!ops.alloc(const_cast<mem_pool_table *>(&table), 1u, page_size, 0, failed));
    blocked = 0;
    assert(krnl_retry_guest_pages(a) && a.guest_page_span_count == 1 && a.guest_pages_used == 6);

    // The allocation that fails to map must itself be retained on failed release.
    allocations_left = count;
    bad_view = blocked = 3 * page_size;
    assert(!ops.alloc(const_cast<mem_pool_table *>(&table), 1u, first.size, 0, failed) && pages_a[2] == blocked);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, last) == free_rc::ok && a.guest_pages_used == 3);
    bad_view = blocked = 0;
    assert(service.drain(&a) == 0 && !a.guest_pages_used && !a.guest_page_span_count);
    allocations_left = count;
    assert(ops.alloc(const_cast<mem_pool_table *>(&table), 1u, 6 * page_size, 0, first));
    blocked = page_size;
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, first) == free_rc::retry);
    assert(krnl_retry_guest_pages(a) && pages_a[0] == blocked); // vmm::quota owns this retry.
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 2u, peer) == free_rc::ok);
    assert(ops.alloc(const_cast<mem_pool_table *>(&table), 2u, 2 * page_size, 0, peer) && pages_b[0] == 2 * page_size);
    blocked = 0;
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 1u, first) == free_rc::ok && page_used[1] && page_used[2]);
    assert(ops.try_free(const_cast<mem_pool_table *>(&table), 2u, peer) == free_rc::ok);

    // Changing the selected machine must not redirect saved callbacks.
    const auto ca = krnl_stage2_control_ops();
    selected = &b;
    const auto cb = krnl_stage2_control_ops();
    selected = &a;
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
    for (bool live : page_used) assert(!live);
    std::puts("Host RAM: two owners, exact spans, partial rollback, reuse and EPT controls PASS");
}
