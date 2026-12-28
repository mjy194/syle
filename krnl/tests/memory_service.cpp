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

extern "C" uint64_t pmm_alloc_page_between(uint64_t min, uint64_t limit);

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
    assert(pmm_init(&boot) && krnl::mem::info().free == 19);

    auto alloc_range = [](uint64_t lo, uint64_t hi) noexcept -> krnl::mem::page {
        const uint64_t pa = pmm_alloc_page_between(lo, hi);
        if (!pa) return {};
        return {krnl::mem::hpa{pa}, krnl::mem::view(krnl::mem::hpa{pa})};
    };

    for (unsigned i = 0; i < 64; ++i) {
        auto middle = alloc_range(LOW_LIMIT + 1, LOW_LIMIT + 2 * PAGE + 1);
        assert(middle && middle.pa.val == LOW_LIMIT + PAGE);
        auto first = alloc_range(LOW_LIMIT, 0);
        auto last = alloc_range(LOW_LIMIT, 0);
        assert(first.pa.val == LOW_LIMIT && last.pa.val == LOW_LIMIT + 2 * PAGE);
        assert(reinterpret_cast<uintptr_t>(first.va.get()) == DIRECT_BASE + LOW_LIMIT);
        assert(!alloc_range(LOW_LIMIT, 0));
        assert(!alloc_range(low + 1, low + 2 * PAGE - 1));
        assert(!alloc_range(low + PAGE, low));
        assert(!alloc_range(UINT64_MAX, 0));
        assert(krnl::mem::used() == 3 && krnl::mem::info().free == 16);
        auto bottom = alloc_range(0, low + PAGE);
        assert(bottom.pa.val == low && bottom.va.get() == pool);
        assert(krnl::mem::free(first) && !krnl::mem::free(first));
        assert(krnl::mem::free(last) && krnl::mem::free(bottom) && krnl::mem::free(middle));
        assert(krnl::mem::used() == 0 && krnl::mem::info().free == 19);
    }

    root = test_root = new_table();
    auto high = alloc_range(LOW_LIMIT, 0);
    assert(high && !krnl::mem::pgt::is_wb(high.pa));
    auto *pte = leaf(reinterpret_cast<uintptr_t>(high.va.get()), 1);
    assert(pte);
    *pte = high.pa.val | NX | 3;
    assert(krnl::mem::pgt::is_wb(high.pa));
    test_pat = 0;
    assert(!krnl::mem::pgt::is_wb(high.pa));
    test_pat = 6;
    test_root += PAGE;
    assert(!krnl::mem::pgt::is_wb(high.pa));
    test_root = root;
    *pte |= 24;
    assert(!krnl::mem::pgt::is_wb(high.pa));
    *pte = high.pa.val | NX | 1;
    assert(!krnl::mem::pgt::is_wb(high.pa));
    *pte = (high.pa.val + PAGE) | NX | 3;
    assert(!krnl::mem::pgt::is_wb(high.pa));
    *pte = 0;
    assert(krnl::mem::free(high));
    using krnl::mem::pgt::cache;
    const auto next = mmio_va_next;
    const auto allocated = krnl::mem::used();
    constexpr uint64_t bar = LOW_LIMIT + 0x100000;
    assert(!krnl::mem::pgt::mmio(bar, PAGE, static_cast<cache>(0xff)));
    assert(mmio_va_next == next && krnl::mem::used() == allocated);
    const auto uc = krnl::mem::pgt::mmio(bar, PAGE, cache::uc);
    const auto wc = krnl::mem::pgt::mmio(bar + PAGE, PAGE, cache::wc);
    assert(uc && reinterpret_cast<uintptr_t>(uc.get()) == next);
    assert(wc && reinterpret_cast<uintptr_t>(wc.get()) == next + PAGE);
    assert((*leaf(next, 0) & (24 | 128)) == 24);
    assert((*leaf(next + PAGE, 0) & (24 | 128)) == 128);
    assert(munmap(pool, low_bytes) == 0);
    std::puts("memory service zone bounds, capacity recovery, high RW/WB walk and MMIO cache modes PASS");
}
