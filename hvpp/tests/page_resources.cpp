#include "../hv/host/page_resources.h"

#include <cassert>
#include <cstdio>
#include <cstring>

#include "../hv/vmx/ept.hpp"

namespace {
    struct allocator {
            uint64_t next{0x1000};
            unsigned allocations{}, wb{}, maps{};
            bool fail_wb{}, fail_map{}, unaligned{};
            alignas(4096) unsigned char bytes[8192];
    };

    uint64_t allocate(void *p) {
        auto &a = *static_cast<allocator *>(p);
        ++a.allocations;
        return a.next;
    }

    bool writeback(void *p, uint64_t) {
        auto &a = *static_cast<allocator *>(p);
        ++a.wb;
        return !a.fail_wb;
    }

    void *map(void *p, uint64_t) {
        auto &a = *static_cast<allocator *>(p);
        ++a.maps;
        return a.fail_map ? nullptr : a.bytes + (a.unaligned ? 1 : 0);
    }
}  // namespace

int main() {
    uint64_t inventory[4]{};
    syle::host::owned_pages pages(inventory, 2);
    assert(!pages.contains(0) && !pages.record(0) && !pages.record(1));
    // Force a collision and prove later keys remain findable.
    uint64_t collision[2]{};
    for (uint64_t p = 4096; p < 0x100000; p += 4096) {
        unsigned h = static_cast<unsigned>(((p >> 12) * UINT64_C(11400714819323198485)) >> 62);
        if (h == 0) {
            if (!collision[0])
                collision[0] = p;
            else {
                collision[1] = p;
                break;
            }
        }
    }
    assert(pages.record(collision[0]) && pages.record(collision[1]));
    assert(pages.contains(collision[1]) && !pages.record(collision[0]));
    for (uint64_t p = 4096; p < 0x100000; p += 4096)
        if (!pages.contains(p))
            (void)pages.record(p);
    assert(!pages.record(0x200000));  // A full inventory never loses its keys.
    assert(pages.contains(collision[0]) && pages.contains(collision[1]));
    std::memset(inventory, 0, sizeof inventory);
    allocator a;
    std::memset(a.bytes, 0xa5, sizeof a.bytes);
    sg_memory_ops ops{&a, allocate, nullptr, map, writeback};
    bool quarantined = false;
    uint64_t rejected = 0, slot = 0;
    syle::host::page_allocator pool(ops, pages, 36, quarantined, rejected);
    assert(pool.allocate(slot) == a.bytes && slot == 0x1000 && pages.contains(slot));
    for (unsigned i = 0; i < 4096; ++i)
        assert(a.bytes[i] == 0);
    assert(!pool.allocate(slot) && a.allocations == 1);  // Never overwrite retained ownership.
    uint64_t duplicate = 0;
    assert(!pool.allocate(duplicate) && quarantined && rejected == slot && !duplicate);
    assert(a.wb == 1 && a.maps == 1);  // Duplicate rejection precedes any memory effect.
    assert(!pool.allocate(duplicate) && a.allocations == 2);
    for (unsigned failure = 0; failure < 3; ++failure) {
        uint64_t other[8]{}, token = 0, bad = 0;
        bool poison = false;
        allocator b;
        b.fail_wb = failure == 0;
        b.fail_map = failure == 1;
        b.unaligned = failure == 2;
        sg_memory_ops o{&b, allocate, nullptr, map, writeback};
        syle::host::owned_pages owned(other, 3);
        syle::host::page_allocator independent(o, owned, 36, poison, bad);
        assert(!independent.allocate(token) && token == 0x1000 && owned.contains(token) && !poison);
    }
    const uint64_t invalid_pages[] = {UINT64_C(0x1001), UINT64_C(1) << 36};
    for (uint64_t invalid : invalid_pages) {
        uint64_t other[4]{}, token = 0, bad = 0;
        bool poison = false;
        allocator b;
        b.next = invalid;
        sg_memory_ops o{&b, allocate, nullptr, map, writeback};
        syle::host::page_allocator invalid_pool(o, syle::host::owned_pages(other, 2), 36, poison, bad);
        assert(!invalid_pool.allocate(token) && poison && bad == invalid && !token && !b.wb && !b.maps);
    }
    uint64_t leaf = 77;
    assert(syle::vmx::ept::leaf(0, 36, 12, 3, 0, leaf) && leaf == 3);
    assert(syle::vmx::ept::leaf(0x200000, 36, 21, 7, 6, leaf) && leaf == 0x2000b7);
    for (unsigned type = 0; type < 8; ++type) {
        leaf = 77;
        bool ok = syle::vmx::ept::leaf(0x1000, 36, 12, 5, type, leaf);
        assert(ok == (type == 0 || type == 1 || type == 4 || type == 5 || type == 6));
        if (!ok)
            assert(leaf == 77);
    }
    leaf = 77;
    assert(!syle::vmx::ept::leaf(0x1000, 36, 21, 7, 6, leaf) && leaf == 77);
    assert(!syle::vmx::ept::leaf(UINT64_C(1) << 36, 36, 12, 7, 6, leaf) && leaf == 77);
    assert(!syle::vmx::ept::leaf(0x1000, 36, 12, 2, 6, leaf) && leaf == 77);
    assert(!syle::vmx::ept::leaf(0x1000, 36, 12, 4, 6, leaf) && leaf == 77);
    std::puts(
        "generic pages/EPT: collision/full set, independent owners, retained failures, quarantine before effects, leaf "
        "encoding PASS");
    return 0;
}
