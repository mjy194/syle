#include "../../include/krnl/mem.hpp"
#include "../../include/syle/boot.h"
#include <cassert>
#include <cstdio>
#include <cstring>

struct efi_desc { uint32_t type, pad; uint64_t base, virt, pages, attr; };
static efi_desc map[12];
static syle_boot_info b;

static void setup() {
    std::memset(&b, 0, sizeof(b));
    std::memset(map, 0, sizeof(map));
    b.magic = SYLE_BOOT_MAGIC; b.version = SYLE_BOOT_VERSION; b.size = sizeof(b);
    b.boot_services_exited = 1; b.descriptor_size = sizeof(map[0]); b.descriptor_version = 1;
    b.memory_map = reinterpret_cast<uintptr_t>(map); b.memory_map_bytes = sizeof(map);
    b.map_buffer = syle_range{reinterpret_cast<uintptr_t>(map), sizeof(map)};
    map[0] = efi_desc{7, 0, 0x100000, 0, 16, 8};
    map[1] = efi_desc{4, 0, 0x200000, 0, 8, 8}; /* firmware never reclaimed */
    map[2] = efi_desc{7, 0, 0x300000, 0, 8, (UINT64_C(1) << 63) | 8};
    map[3] = efi_desc{7, 0, 0xffffe000, 0, 4, 8}; /* crosses 4GiB */
    map[4] = efi_desc{7, 0, 0x400000, 0, 8, 8};
    map[5] = efi_desc{7, 0, 0x500000, 0, 8, 8};
    map[6] = efi_desc{7, 0, 0x600000, 0, 8, 8};
    map[7] = efi_desc{7, 0, 0x80000, 0, 16, 8}; /* low memory excluded */
    map[8] = efi_desc{7, 0, 0x700000, 0, 8, 0x1008};
    map[9] = efi_desc{7, 0, 0x800000, 0, 8, 0x2008};
    map[10] = efi_desc{7, 0, 0x900000, 0, 8, 0x20008};
    map[11] = efi_desc{7, 0, 0xa00000, 0, 8, 1}; /* UC-only: not allocatable */
    b.acpi_rsdp = 0x400042; b.inherited_rsp = 0x500124; b.inherited_cr3 = 0x600000;
    b.image = syle_range{0x102001, 1};
    b.kernel_image = syle_range{0x104000, 4096};
    b.user_image = syle_range{0x106001, 31};
    b.user_image_buffer = syle_range{0x106000, 8192};
    b.framebuffer.base = 0x108fff; b.framebuffer.size = 2; /* touches two pages */
}

static void fail_closed() {
    assert(!krnl::mem::init(&b));
    assert(!krnl::mem::alloc());
    const auto s = krnl::mem::info();
    assert(!s.usable && !s.free && !s.used);
}

int main(int argc, char **argv) {
    using namespace krnl::mem;
    if (argc > 1 && (!std::strcmp(argv[1], "zero") || !std::strcmp(argv[1], "single"))) {
        setup(); b.memory_map_bytes = sizeof(map[0]);
        map[0] = efi_desc{7, 0, 0x100000, 0, 1, 8};
        if (!std::strcmp(argv[1], "zero")) b.kernel_image = syle_range{0x100000, 4096};
        assert(init(&b));
        const uint64_t p = alloc().pa.val;
        if (!std::strcmp(argv[1], "zero")) {
            assert(!p && !info().usable);
            assert(!free(hpa{0x100000}));
        } else {
            assert(p == 0x100000 && !alloc());
            assert(free(hpa{p}) && alloc().pa.val == p);
            assert(info().used == 1 && !info().free);
        }
        std::puts("PMM.ZERO_SINGLE_BOUNDARY_PASS");
        return 0;
    }
    if (argc > 1 && !std::strcmp(argv[1], "cap")) {
        setup(); b.memory_map_bytes = sizeof(map[0]);
        map[0] = efi_desc{7, 0, kDirectMapLimit - 4096, 0, 2, 8};
        assert(init(&b));
        assert(limit() == kDirectMapLimit);
        assert(info().usable == 1);
        assert(alloc().pa.val == kDirectMapLimit - 4096);
        assert(!alloc());
        assert(free(hpa{kDirectMapLimit - 4096}));
        assert(!free(hpa{kDirectMapLimit}));
        std::puts("PMM.CANONICAL_CAP_TEST_PASS");
        return 0;
    }
    if (argc > 1 && !std::strcmp(argv[1], "cpu")) {
        setup(); fail_closed(); std::puts("PMM.INVALID_CPU_TEST_PASS"); return 0;
    }
    if (argc > 1 && !std::strcmp(argv[1], "sparse")) {
        setup(); b.memory_map_bytes = 2 * sizeof(map[0]);
        map[0] = efi_desc{7, 0, UINT64_C(1) << 40, 0, 3, 8};
        map[1] = efi_desc{7, 0, UINT64_C(1) << 45, 0, 2, 8};
        assert(init(&b)); assert(info().usable == 5);
        assert(alloc_above(UINT64_C(1) << 45).pa.val == (UINT64_C(1) << 45));
        assert(alloc().pa.val == (UINT64_C(1) << 40));
        assert(!alloc_below(UINT64_C(1) << 40));
        assert(!free(hpa{(UINT64_C(1) << 40) + 0x10000}));
        std::puts("PMM.SPARSE_TEST_PASS");
        return 0;
    }
    if (argc > 1) {
        setup();
        b.memory_map_bytes = sizeof(map[0]);
        map[0] = efi_desc{7, 0, UINT64_C(0x100000000), 0, kMaxRanges * 2 + 2, 8};
        assert(init(&b));
        const uint64_t base = UINT64_C(0x100000000);
        for (unsigned i = 0; i < kMaxRanges * 2 + 2; ++i) assert(alloc().pa.val == base + i * 4096);
        for (unsigned i = 0; i < kMaxRanges; ++i) assert(free(hpa{base + i * 8192}));
        const auto before = info();
        assert(!free(hpa{base + kMaxRanges * 8192}));
        assert(info().free == before.free);
        assert(free(hpa{base + 4096})); /* merge two extents */
        assert(free(hpa{base + kMaxRanges * 8192}));
        assert(!free(hpa{base + kMaxRanges * 8192}));
        std::puts("PMM.FRAGMENTATION_TEST_PASS");
        return 0;
    }
    assert(!init(nullptr)); assert(!free(hpa{0x100000}));
    setup(); b.memory_map_bytes = (kMaxDescriptors + 1) * sizeof(map[0]);
    b.map_buffer.size = b.memory_map_bytes; fail_closed(); /* rejected before descriptor dereference */
    setup(); b.descriptor_version = 2; fail_closed();
    setup(); b.memory_map_bytes--; fail_closed();
    setup(); b.descriptor_size = 39; fail_closed();
    setup(); b.map_buffer.size--; fail_closed();
    setup(); b.memory_map = UINT64_MAX - 16; b.map_buffer.base = b.memory_map; fail_closed();
    setup(); b.kernel_image = syle_range{UINT64_MAX, 2}; fail_closed();
    setup(); map[0].pages = 0; fail_closed();
    setup(); map[0].base++; fail_closed();
    setup(); map[0].pages = UINT64_MAX; fail_closed();
    setup(); map[1].base = 0x100000; fail_closed();
    setup(); map[1].base = 0x10f000; fail_closed();
    setup(); b.reclaim_allowed = 1; fail_closed();
    setup(); map[3].base = (UINT64_C(1) << PMM_TEST_PHYS_BITS) - 4096;
    fail_closed(); /* valid arithmetic, but RAM crosses CPU physical width */
    setup(); assert(init(&b));
    assert(limit() == (UINT64_C(1) << PMM_TEST_PHYS_BITS));
    assert(!alloc_above(UINT64_MAX));
    assert(!alloc_above(limit()));
    assert(!alloc_below(0x100000));
    uint64_t high = alloc_above(UINT64_C(0x100000000)).pa.val;
    assert(high == UINT64_C(0x100000000));
    assert(free(hpa{high}));
    high = alloc_above(UINT64_C(0x100000001)).pa.val;
    assert(high == UINT64_C(0x100001000));
    assert(free(hpa{high}));
    uint64_t low = alloc_below(0x101001).pa.val;
    assert(low == 0x100000); assert(free(hpa{low}));
    auto s = info(); assert(s.usable == 14 && s.free == 14);
    uint64_t pages[14];
    for (unsigned i = 0; i < 14; ++i) {
        pages[i] = alloc().pa.val; assert(pages[i]);
        assert(pages[i] % 4096 == 0 && pages[i] < limit());
        assert((pages[i] >= 0x100000 && pages[i] < 0x110000) || pages[i] >= 0xffffe000);
        assert(pages[i] != 0x102000 && pages[i] != 0x104000 && pages[i] != 0x106000 &&
               pages[i] != 0x107000 && pages[i] != 0x108000 && pages[i] != 0x109000);
        for (unsigned j = 0; j < i; ++j) assert(pages[j] != pages[i]);
    }
    assert(!alloc()); assert(!init(&b));
    s = info(); assert(s.used == 14 && !s.free);
    assert(!free(hpa{0})); assert(!free(hpa{limit()}));
    assert(!free(hpa{pages[0] + 1})); assert(!free(hpa{0x102000}));
    assert(!free(hpa{0x200000}));
    assert(free(hpa{pages[0]})); assert(!free(hpa{pages[0]}));
    assert(alloc().pa.val == pages[0]);
    for (unsigned i = 0; i < 14; ++i) assert(free(hpa{pages[i]}));
    s = info(); assert(s.free == 14 && !s.used);
    std::puts("PMM.TESTS_PASS");
}
