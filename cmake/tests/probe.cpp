#include <atomic>
#include <cstddef>
#include <new>
#include <span>
#include "probe.h"

#if __cplusplus != 202002L || __STDC_HOSTED__ || !defined(SYLE_KERNEL)
#error C++20 and the freestanding machine definitions are required
#endif
#if defined(__EXCEPTIONS) || defined(__GXX_RTTI)
#error Exceptions and RTTI are outside the current runtime contract
#endif
static_assert(sizeof(wchar_t) == 2);
static_assert(std::atomic<unsigned>::is_always_lock_free);

namespace {
constinit unsigned destroyed{};
struct record {
    probe_record _data{L'A', UINT64_C(0x123456789abcdef0), 0};
    std::atomic<unsigned> _count{0};
    ~record() noexcept { ++destroyed; }
};
// Nonzero defaults belong to live objects, not to the large global pool.
alignas(record) constinit std::byte pool[65536]{};

struct scoped_record {
    record* _ptr;
    ~scoped_record() noexcept { _ptr->~record(); }
};

int use_record() noexcept
{
    std::span<std::byte> bytes(pool);
    if (bytes.size() != 65536 || bytes.back() != std::byte{}) return 1;
    auto* object = ::new (static_cast<void*>(bytes.data())) record{};
    scoped_record cleanup{object};
    object->_data._count = object->_count.fetch_add(1, std::memory_order_relaxed) + 1;
    return c_probe(&object->_data) ? 0 : 2;
}
}

extern "C" int cxx_probe(void)
{
    const int result = use_record();
    return result ? result : (destroyed == 1 && probe_calls == 1 ? 0 : 3);
}
