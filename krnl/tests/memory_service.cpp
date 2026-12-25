// Low host storage backs the actual PMM and page-table walk. High HPAs are synthetic.
#define PAGING_HOST_TEST
#include "../paging/paging.cpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <sys/mman.h>

char __kernel_start[1], __text_end[1], __rodata_start[1], __rodata_end[1], __kernel_end[1];
static uint64_t test_root, test_pat = 6;
int paging_test_context() { return 1; }
void paging_test_flush() {}
uint64_t paging_test_cr3() { return test_root; }
uint64_t paging_test_cr4() { return 0; }
uint64_t paging_test_pat() { return test_pat; }
void panic(const char *) { std::abort(); }
void log_text(const char *) {}
void log_hex(uint64_t) {}

int main() {
    constexpr uint64_t low_bytes = 16 * PAGE;
    void *pool = mmap(nullptr, low_bytes, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    assert(pool != MAP_FAILED);
    const auto low = reinterpret_cast<uintptr_t>(pool);
    struct efi_desc {
        uint32_t type, pad;
        uint64_t base, virt, pages, attr;
    } map[] = {{7, 0, low, 0, 16, 8}, {7, 0, LOW_LIMIT, 0, 3, 8}};
    syle_boot_info boot{};
    boot.magic = SYLE_BOOT_MAGIC;
    boot.version = SYLE_BOOT_VERSION;
    boot.size = sizeof(boot);
    boot.boot_services_exited = 1;
    boot.descriptor_size = sizeof(map[0]);
    boot.descriptor_version = 1;
    boot.memory_map = reinterpret_cast<uintptr_t>(map);
    boot.memory_map_bytes = sizeof(map);
    boot.map_buffer = {boot.memory_map, sizeof(map)};
    auto &mem = krnl::mem::ref();
    assert(mem.init(boot) && mem.get_stats().free == 19);

    for (unsigned i = 0; i < 64; ++i) {
        auto middle = mem.alloc({LOW_LIMIT + 1, LOW_LIMIT + 2 * PAGE + 1});
        assert(middle && middle.physical.value == LOW_LIMIT + PAGE);
        auto first = mem.alloc({LOW_LIMIT, 0});
        auto last = mem.alloc({LOW_LIMIT, 0});
        assert(first.physical.value == LOW_LIMIT && last.physical.value == LOW_LIMIT + 2 * PAGE);
        assert(reinterpret_cast<uintptr_t>(first.view.get()) == DIRECT_BASE + LOW_LIMIT);
        assert(!mem.alloc({LOW_LIMIT, 0}));
        assert(!mem.alloc({low + 1, low + 2 * PAGE - 1}));
        assert(!mem.alloc({low + PAGE, low}));
        assert(!mem.alloc({UINT64_MAX, 0}));
        assert(mem.allocated() == 3 && mem.get_stats().free == 16);
        auto bottom = mem.alloc({0, low + PAGE});
        assert(bottom.physical.value == low && bottom.view.get() == pool);
        assert(mem.release(first) && !mem.release(first));
        assert(mem.release(last) && mem.release(bottom) && mem.release(middle));
        assert(mem.allocated() == 0 && mem.get_stats().free == 19);
    }

    root = test_root = new_table();
    auto high = mem.alloc({LOW_LIMIT, 0});
    auto &pages = krnl::page::ref();
    assert(high && !pages.is_wb(high.physical));
    auto *pte = leaf(reinterpret_cast<uintptr_t>(high.view.get()), 1);
    assert(pte);
    *pte = high.physical.value | NX | 3;
    assert(pages.is_wb(high.physical));
    test_pat = 0;
    assert(!pages.is_wb(high.physical));
    test_pat = 6;
    test_root += PAGE;
    assert(!pages.is_wb(high.physical));
    test_root = root;
    *pte |= 24;
    assert(!pages.is_wb(high.physical));
    *pte = high.physical.value | NX | 1;
    assert(!pages.is_wb(high.physical));
    *pte = (high.physical.value + PAGE) | NX | 3;
    assert(!pages.is_wb(high.physical));
    *pte = 0;
    assert(mem.release(high));
    using krnl::page::cache;
    const auto next = mmio_va_next;
    const auto allocated = mem.allocated();
    constexpr uint64_t bar = LOW_LIMIT + 0x100000;
    assert(!pages.map_mmio({bar, PAGE}, cache::wb));
    assert(!pages.map_mmio({bar, PAGE}, static_cast<cache>(0xff)));
    assert(mmio_va_next == next && mem.allocated() == allocated);
    const auto uc = pages.map_mmio({bar, PAGE}, cache::uc);
    const auto wc = pages.map_mmio({bar + PAGE, PAGE}, cache::wc);
    assert(uc && uc.caching == cache::uc && reinterpret_cast<uintptr_t>(uc.virtual_base.get()) == next);
    assert(wc && wc.caching == cache::wc && reinterpret_cast<uintptr_t>(wc.virtual_base.get()) == next + PAGE);
    assert((*leaf(next, 0) & (24 | 128)) == 24);
    assert((*leaf(next + PAGE, 0) & (24 | 128)) == 128);
    assert(munmap(pool, low_bytes) == 0);
    std::puts("memory service zone bounds, capacity recovery, high RW/WB walk and MMIO cache modes PASS");
}
