#include "../../include/krnl/mem.hpp"
#include <cassert>

extern "C" void pna_test_guard(bool);

extern "C" void test_service_guard(uint64_t leased) {
    auto &mem = krnl::mem::ref();
    const auto baseline = mem.allocated();
    assert(!mem.release(leased));
    auto page = mem.alloc({leased + 4096, leased + 8192});
    assert(page && page.physical.value == leased + 4096);
    pna_test_guard(false);
    assert(!mem.alloc() && !mem.alloc({}));
    assert(!mem.release(page) && page);
    pna_test_guard(true);
    assert(mem.release(page) && !page && mem.allocated() == baseline);
}
