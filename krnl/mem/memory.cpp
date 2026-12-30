#include "../../include/krnl/mem.hpp"
#include "../../include/syle/boot.h"
#include "../../include/syle/boot_validate.h"
#include "../sync/spinlock.hpp"
#include <cstddef>

namespace krnl::mem {

    namespace {

        constexpr uint32_t kEfiConventional = 7u;
        constexpr uint64_t kEfiWb = UINT64_C(8);
        constexpr uint64_t kEfiRuntime = UINT64_C(1) << 63;
        constexpr uint64_t kEfiProtected = UINT64_C(0x1000) | UINT64_C(0x2000) | UINT64_C(0x20000);

        struct extent final {
            uint64_t start{};
            uint64_t end{}; /* page-aligned, exclusive end */
        };

        struct descriptor final {
            uint32_t type{};
            uint64_t base{};
            uint64_t pages{};
            uint64_t attributes{};
        };

        struct pmm_counters final {
            uint64_t usable_pages{};
            uint64_t free_pages{};
            uint64_t allocated_pages{};
        };

        extent g_eligible[kMaxRanges]{};
        extent g_available[kMaxRanges]{};
        unsigned g_eligible_count{};
        unsigned g_available_count{};
        uint64_t g_address_limit{};
        pmm_counters g_stats{};
        bool g_ready{};
        constinit sync::irq_spinlock<sync::lock_rank::pmm> g_pmm_lock{};

        uint64_t cpu_limit() noexcept {
#ifdef PMM_TEST_PHYS_BITS
            unsigned bits = PMM_TEST_PHYS_BITS;
#else
            uint32_t a, b, c, d;
            __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000u), "c"(0));
            if (a < 0x80000008u)
                return 0;
            __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000008u), "c"(0));
            unsigned bits = a & 255u;
#endif
            if (bits < 32 || bits > 52)
                return 0;
            return UINT64_C(1) << bits;
        }

        /* Sorted insertion/coalescing; capacity failure never changes the list. */
        bool insert_extent(extent *list, unsigned *count, uint64_t start, uint64_t end) noexcept {
            unsigned i = 0;
            while (i < *count && list[i].end < start)
                ++i;
            unsigned j = i;
            while (j < *count && list[j].start <= end) {
                if (list[j].start < start)
                    start = list[j].start;
                if (list[j].end > end)
                    end = list[j].end;
                ++j;
            }
            if (i == j && *count == kMaxRanges)
                return false;
            if (i == j) {
                for (unsigned k = *count; k > i; --k)
                    list[k] = list[k - 1];
                ++*count;
            } else {
                for (unsigned k = j; k < *count; ++k)
                    list[i + 1 + k - j] = list[k];
                *count -= j - i - 1;
            }
            list[i] = extent{start, end};
            return true;
        }

        void remove_at(extent *list, unsigned *count, unsigned i) noexcept {
            for (unsigned j = i + 1; j < *count; ++j)
                list[j - 1] = list[j];
            --*count;
        }

        uint64_t read64(const unsigned char *p) noexcept {
            uint64_t v = 0;
            for (unsigned i = 0; i < 8; ++i)
                v |= static_cast<uint64_t>(p[i]) << (i * 8);
            return v;
        }

        descriptor descriptor_at(const syle_boot_info *b, uint64_t i) noexcept {
            const auto *p = reinterpret_cast<const unsigned char *>(static_cast<uintptr_t>(b->memory_map)) +
                            i * b->descriptor_size;
            descriptor d{};
            for (unsigned j = 0; j < 4; ++j)
                d.type |= static_cast<uint32_t>(p[j]) << (j * 8);
            d.base = read64(p + 8);
            d.pages = read64(p + 24);
            d.attributes = read64(p + 32);
            return d;
        }

        bool range_valid(syle_range r) noexcept {
            return r.size <= UINT64_MAX - r.base;
        }

        bool reserve_range(syle_range r) noexcept {
            if (!r.size || r.base >= g_address_limit)
                return true;
            uint64_t end = r.base + r.size;
            if (end > g_address_limit)
                end = g_address_limit;
            uint64_t start = r.base & ~(kPageSize - 1);
            end = (end + kPageSize - 1) & ~(kPageSize - 1);
            for (unsigned i = 0; i < g_eligible_count;) {
                const extent e = g_eligible[i];
                if (start >= e.end || end <= e.start) {
                    ++i;
                    continue;
                }
                if (start <= e.start && end >= e.end) {
                    remove_at(g_eligible, &g_eligible_count, i);
                    continue;
                }
                if (start <= e.start) {
                    g_eligible[i].start = end;
                } else if (end >= e.end) {
                    g_eligible[i].end = start;
                } else {
                    if (g_eligible_count == kMaxRanges)
                        return false;
                    for (unsigned j = g_eligible_count; j > i + 1; --j)
                        g_eligible[j] = g_eligible[j - 1];
                    g_eligible[i].end = start;
                    g_eligible[i + 1] = extent{end, e.end};
                    ++g_eligible_count;
                }
                ++i;
            }
            return true;
        }

        uint64_t allocate_raw(uint64_t min, uint64_t max) noexcept {
            sync::irq_lock_guard guard(g_pmm_lock);
            if (!g_ready || min >= max || min >= g_address_limit)
                return 0;
            if (max > g_address_limit)
                max = g_address_limit;
            min = (min + kPageSize - 1) & ~(kPageSize - 1);
            max &= ~(kPageSize - 1);
            for (unsigned i = 0; i < g_available_count; ++i) {
                const extent e = g_available[i];
                const uint64_t p = e.start > min ? e.start : min;
                if (p >= e.end || p >= max)
                    continue;
                const uint64_t end = p + kPageSize;
                if (p > e.start && end < e.end) {
                    if (g_available_count == kMaxRanges)
                        return 0;
                    for (unsigned j = g_available_count; j > i + 1; --j)
                        g_available[j] = g_available[j - 1];
                    g_available[i].end = p;
                    g_available[i + 1] = extent{end, e.end};
                    ++g_available_count;
                } else if (p == e.start && end == e.end) {
                    remove_at(g_available, &g_available_count, i);
                } else if (p == e.start) {
                    g_available[i].start = end;
                } else {
                    g_available[i].end = p;
                }
                --g_stats.free_pages;
                ++g_stats.allocated_pages;
                return p;
            }
            return 0;
        }

        page make_page(uint64_t value) noexcept {
            if (!value)
                return {};
            const auto v = view(hpa{value});
            if (!v)
                return {};
            return {hpa{value}, v};
        }

    }  // namespace

    bool init(const syle_boot_info *b) noexcept {
        sync::irq_lock_guard guard(g_pmm_lock);
        /* Never erase ownership for an already initialized allocator. */
        if (g_ready)
            return false;
        g_eligible_count = g_available_count = 0;
        g_stats = {};
        const uint64_t physical_limit = cpu_limit();
        const uint64_t addr_limit = physical_limit < kDirectMapLimit ? physical_limit : kDirectMapLimit;
        __atomic_store_n(&g_address_limit, addr_limit, __ATOMIC_RELEASE);
        if (!physical_limit)
            return false;
        if (!b || b->magic != SYLE_BOOT_MAGIC || b->version != SYLE_BOOT_VERSION ||
            b->size != sizeof(*b) || b->boot_services_exited != 1 || b->reclaim_allowed ||
            !b->memory_map || !b->memory_map_bytes || b->descriptor_size < 40 ||
            b->descriptor_size % 8 || b->descriptor_version != 1 ||
            b->memory_map_bytes % b->descriptor_size ||
            b->memory_map_bytes > UINT64_MAX - b->memory_map ||
            b->map_buffer.base != b->memory_map || b->memory_map_bytes > b->map_buffer.size)
            return false;
        const uint64_t count = b->memory_map_bytes / b->descriptor_size;
        if (count > kMaxDescriptors)
            return false;
        const syle_range ranges[] = {
            {0, UINT64_C(0x100000)},
            b->image,
            b->kernel_image,
            b->user_image,
            b->user_image_buffer,
            b->map_buffer,
            {reinterpret_cast<uintptr_t>(b), sizeof(*b)},
            {b->framebuffer.base, b->framebuffer.size},
        };
        for (const auto &r : ranges)
            if (!range_valid(r))
                return false;
        for (uint64_t i = 0; i < count; ++i) {
            const descriptor a = descriptor_at(b, i);
            if (a.base % kPageSize || !a.pages || a.pages > (UINT64_MAX - a.base) / kPageSize)
                return false;
            const uint64_t end = a.base + a.pages * kPageSize;
            if (((a.type >= 1 && a.type <= 7) || a.type == 9 || a.type == 10 || a.type == 14) &&
                end > physical_limit)
                return false;
            for (uint64_t j = 0; j < i; ++j) {
                const descriptor d = descriptor_at(b, j);
                if (a.base < d.base + d.pages * kPageSize && d.base < end)
                    return false;
            }
        }
        /* Live state is published only after all ranges and reservations succeed. */
        for (uint64_t i = 0; i < count; ++i) {
            const descriptor d = descriptor_at(b, i);
            uint64_t end = d.base + d.pages * kPageSize;
            if (d.type != kEfiConventional || !(d.attributes & kEfiWb) ||
                (d.attributes & (kEfiRuntime | kEfiProtected)) || d.base >= g_address_limit)
                continue;
            /* Keep entire descriptors containing opaque inherited objects. Their
             * sizes are not known well enough to reclaim a neighboring page. */
            if (syle_boot_has_inherited_object(b, d.base, end))
                continue;
            if (end > g_address_limit)
                end = g_address_limit;
            if (!insert_extent(g_eligible, &g_eligible_count, d.base, end))
                return false;
        }
        for (const auto &r : ranges)
            if (!reserve_range(r))
                return false;
        for (unsigned i = 0; i < g_eligible_count; ++i) {
            g_available[i] = g_eligible[i];
            g_stats.usable_pages += (g_eligible[i].end - g_eligible[i].start) / kPageSize;
        }
        g_available_count = g_eligible_count;
        g_stats.free_pages = g_stats.usable_pages;
        g_ready = true;
        return true;
    }

    page alloc() noexcept {
        return make_page(allocate_raw(0, limit()));
    }

    page alloc_below(uint64_t lim) noexcept {
        return make_page(allocate_raw(0, lim));
    }

    page alloc_above(uint64_t min) noexcept {
        return make_page(allocate_raw(min, limit()));
    }

    page alloc_between(uint64_t min, uint64_t lim) noexcept {
        return make_page(allocate_raw(min, lim ? lim : limit()));
    }

    page alloc_zero() noexcept {
        page p = alloc();
        if (!p)
            return {};
        auto *bytes = p.va.get();
        for (size_t i = 0u; i < kPageSize; ++i)
            bytes[i] = std::byte{0};
        return p;
    }

    bool free(hpa pa) noexcept {
        sync::irq_lock_guard guard(g_pmm_lock);
        const uint64_t address = pa.val;
        if (!g_ready || !address || address % kPageSize || address >= g_address_limit)
            return false;
        bool admitted = false;
        for (unsigned i = 0; i < g_eligible_count; ++i)
            if (address >= g_eligible[i].start && address < g_eligible[i].end) {
                admitted = true;
                break;
            }
        if (!admitted)
            return false;
        for (unsigned i = 0; i < g_available_count; ++i)
            if (address >= g_available[i].start && address < g_available[i].end)
                return false;
        /* Eligible and not free means allocated. If fragmentation fills metadata,
         * refuse the free unchanged; the caller still owns that page and may retry. */
        if (!insert_extent(g_available, &g_available_count, address, address + kPageSize))
            return false;
        ++g_stats.free_pages;
        --g_stats.allocated_pages;
        return true;
    }

    bool free(page &p) noexcept {
        if (!p)
            return false;
        if (!free(p.pa))
            return false;
        p = {};
        return true;
    }

    krnl::ptr<std::byte> view(hpa physical) noexcept {
        const uint64_t va = direct_map_va(physical.val, limit());
        return va ? krnl::ptr<std::byte>(static_cast<uintptr_t>(va)) : krnl::ptr<std::byte>{};
    }

    stats info() noexcept {
        sync::irq_lock_guard guard(g_pmm_lock);
        return {g_address_limit, g_stats.usable_pages, g_stats.free_pages, g_stats.allocated_pages};
    }

    uint64_t limit() noexcept {
        return __atomic_load_n(&g_address_limit, __ATOMIC_ACQUIRE);
    }

    uint64_t used() noexcept {
        sync::irq_lock_guard guard(g_pmm_lock);
        return g_stats.allocated_pages;
    }

}  // namespace krnl::mem
