#include "../mem/firmware.h"
extern "C" {
#include "../firmware_memory.h"
#include "../core/instance.h"
}
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
constexpr unsigned page_count = FWM_RAM_PAGES + FWM_FLASH_PAGES + FWM_TABLE_PAGES + 1;
constexpr uint64_t base = UINT64_C(0x100000000);
struct allocator {
    unsigned char* _bytes{};
    bool _used[page_count]{};
    unsigned _allocations{}, _releases{}, _live{}, _maps{};
    unsigned _fail_allocate{}, _fail_release{}, _duplicate_at{}, _fail_map{};
};
struct guards {
    const firmware_memory* _memory{};
    bool _release{}, _retain{};
    unsigned _release_calls{}, _retain_calls{};
    bool _reenter{};
    unsigned _reentry_checks{};
};
allocator pages;
firmware_memory memory;
firmware_memory foreign_memory;
guards checks{&memory};
bool register_allowed{};
unsigned registrations{};
const hv_instance_service* registered_service{};
void* registered_context{};
unsigned provider_identity;
const sg_memory_ops* reentry_allocation{};
const unsigned char* reentry_code{};
const unsigned char* reentry_vars{};

void attempt_reentry(guards& guard) {
    if (!guard._reenter) return;
    ++guard._reentry_checks;
    fwm_cpp_info before{}, after{};
    assert(fwm_cpp_query(guard._memory, &before));
    assert(!fwm_cpp_release(&memory));
    assert(!fwm_cpp_retain(&memory));
    assert(!fwm_cpp_publish(&memory));
    assert(!fwm_cpp_can_reset(&memory, false) && !fwm_cpp_can_reset(&memory, true));
    assert(!fwm_cpp_warm_reset(&memory, reentry_code, 4096));
    assert(!fwm_cpp_prepare(&memory, reentry_allocation, reentry_code, 4096, reentry_vars, 4096, 36));
    assert(registered_service->drain(registered_context) != 0);
    assert(fwm_cpp_query(guard._memory, &after));
    assert(before.phase == after.phase && before.generation == after.generation && before.published == after.published);
}

unsigned index(uint64_t physical) {
    assert(physical >= base && (physical - base) / 4096 < page_count && !(physical & 4095));
    return static_cast<unsigned>((physical - base) / 4096);
}
uint64_t allocate(void* context) {
    auto& pool = *static_cast<allocator*>(context);
    const unsigned request = ++pool._allocations;
    if (request == pool._fail_allocate) return 0;
    if (request == pool._duplicate_at) return base;
    assert(request <= page_count && !pool._used[request - 1]);
    pool._used[request - 1] = true;
    ++pool._live;
    return base + static_cast<uint64_t>(request - 1) * 4096;
}
bool release(void* context, uint64_t physical) {
    auto& pool = *static_cast<allocator*>(context);
    const unsigned slot = index(physical);
    assert(pool._used[slot]);
    ++pool._releases;
    if (slot + 1 == pool._fail_release) return false;
    pool._used[slot] = false;
    --pool._live;
    return true;
}
void* map(void* context, uint64_t physical) {
    auto& pool = *static_cast<allocator*>(context);
    const unsigned slot = index(physical);
    assert(pool._used[slot]);
    if (++pool._maps == pool._fail_map) return nullptr;
    return pool._bytes + static_cast<size_t>(slot) * 4096;
}
bool writeback(void* context, uint64_t physical) {
    auto& pool = *static_cast<allocator*>(context);
    return pool._used[index(physical)];
}
bool can_release(void* context, const firmware_memory* original) {
    auto& guard = *static_cast<guards*>(context);
    assert(original == guard._memory);
    ++guard._release_calls;
    attempt_reentry(guard);
    return guard._release;
}
bool can_retain(void* context, const firmware_memory* original) {
    auto& guard = *static_cast<guards*>(context);
    assert(original == guard._memory);
    ++guard._retain_calls;
    attempt_reentry(guard);
    return guard._retain;
}
void reset_allocator() {
    assert(!pages._live);
    auto* bytes = pages._bytes;
    pages = allocator{};
    pages._bytes = bytes;
}
fwm_cpp_info info() {
    fwm_cpp_info result{};
    assert(fwm_cpp_query(&memory, &result));
    return result;
}
}

extern "C" bool hv_management_register_service(const hv_instance_service* service,
                                                void* context, const void** identity) {
    ++registrations;
    if (!register_allowed) return false;
    if (registered_service && (registered_service != service || registered_context != context)) return false;
    registered_service = service;
    registered_context = context;
    *identity = &provider_identity;
    return true;
}

int main() {
    void* allocation_bytes = std::malloc(static_cast<size_t>(page_count) * 4096 + 4095);
    assert(allocation_bytes);
    pages._bytes = reinterpret_cast<unsigned char*>((reinterpret_cast<uintptr_t>(allocation_bytes) + 4095) & ~uintptr_t{4095});
    const sg_memory_ops allocation{&pages, allocate, release, map, writeback};
    const fwm_cpp_lifecycle_ops lifecycle{&checks, can_release, can_retain};
    unsigned char code[4096]{}, vars[4096]{};
    code[0] = 0x5a;
    reentry_allocation = &allocation;
    reentry_code = code;
    reentry_vars = vars;

    assert(!fwm_cpp_bind(&memory, &lifecycle));
    assert(!fwm_cpp_prepare(&memory, &allocation, code, sizeof code, vars, sizeof vars, 36));
    assert(!pages._allocations && !info().hv_identity);
    register_allowed = true;
    assert(fwm_cpp_bind(&memory, &lifecycle));
    assert(fwm_cpp_bind(&memory, &lifecycle));
    assert(info().hv_identity == &provider_identity && info().vm_identity == &checks);
    assert(!fwm_cpp_bind(&foreign_memory, &lifecycle));
    assert(fwm_cpp_can_reset(&memory, false) && !fwm_cpp_can_reset(&memory, true));
    assert(registered_service->drain(registered_context) == 0);

    // Real fwm_prepare unwinds unsuccessfully. Its exact HPA and callbacks must
    // survive; neither a new generation nor fresh-domain ZERO may overwrite it.
    pages._fail_allocate = 2;
    pages._fail_release = 1;
    assert(!fwm_cpp_prepare(&memory, &allocation, code, sizeof code, vars, sizeof vars, 36));
    assert(info().phase == fwm_cpp_failed && info().generation == 1 && !info().published);
    assert(pages._live == 1 && memory.ram[0] == base && memory.owner.context == &pages);
    assert(!fwm_cpp_can_reset(&memory, false));
    const unsigned allocations_before = pages._allocations;
    assert(!fwm_cpp_prepare(&memory, &allocation, code, sizeof code, vars, sizeof vars, 36));
    assert(pages._allocations == allocations_before);
    assert(registered_service->drain(registered_context) != 0);
    assert(!fwm_cpp_release(&memory) && pages._live == 1);
    assert(!checks._release_calls); // Never published: no hardware proof invented.
    pages._fail_release = 0;
    assert(fwm_cpp_release(&memory) && !pages._live && !memory.owner.release);
    assert(info().phase == fwm_cpp_closed && fwm_cpp_can_reset(&memory, false));

    reset_allocator();
    assert(fwm_cpp_prepare(&memory, &allocation, code, sizeof code, vars, sizeof vars, 36));
    const uint64_t first_page = memory.ram[0];
    const unsigned full_count = pages._live;
    assert(full_count == FWM_RAM_PAGES + 2 + FWM_TABLE_PAGES);
    assert(info().phase == fwm_cpp_ready && info().generation == 2);
    checks._reenter = true;
    assert(fwm_cpp_publish(&memory) && info().published);
    const unsigned released_before = pages._releases;
    assert(!fwm_cpp_release(&memory) && !fwm_cpp_retain(&memory));
    assert(pages._releases == released_before && pages._live == full_count && memory.prepared);
    assert(info().phase == fwm_cpp_published);
    assert(!fwm_cpp_can_reset(&memory, false) && registered_service->drain(registered_context) != 0);

    checks._retain = true;
    assert(fwm_cpp_retain(&memory) && info().phase == fwm_cpp_retained);
    assert(fwm_cpp_can_reset(&memory, true) && !fwm_cpp_can_reset(&memory, false));
    assert(memory.ram[0] == first_page && pages._live == full_count);
#ifdef SYLE_M2_WINDOWS
    static_cast<unsigned char*>(map(&pages, first_page))[0] = 0xa5;
    checks._retain = false;
    assert(!fwm_cpp_warm_reset(&memory, code, sizeof code));
    assert(info().phase == fwm_cpp_retained && info().generation == 2);
    checks._retain = true;
    assert(fwm_cpp_warm_reset(&memory, code, sizeof code));
    assert(info().phase == fwm_cpp_ready && info().generation == 3 && info().published);
    assert(memory.ram[0] == first_page && pages._live == full_count);
    assert(!static_cast<unsigned char*>(map(&pages, first_page))[0]);
    assert(fwm_cpp_publish(&memory));
    // A later failed warm reset may have cleared a prefix of RAM. It must
    // retain the same bank and reject both fresh ZERO and another warm retry.
    assert(fwm_cpp_retain(&memory));
    static_cast<unsigned char*>(map(&pages, first_page))[0] = 0xa5;
    static_cast<unsigned char*>(map(&pages, memory.ram[1]))[0] = 0x5a;
    pages._fail_map = pages._maps + 2;
    assert(!fwm_cpp_warm_reset(&memory, code, sizeof code));
    pages._fail_map = 0;
    assert(info().phase == fwm_cpp_failed && info().generation == 4 && info().published);
    assert(!fwm_cpp_can_reset(&memory, false) && !fwm_cpp_can_reset(&memory, true));
    assert(!fwm_cpp_retain(&memory) && !fwm_cpp_warm_reset(&memory, code, sizeof code));
    assert(memory.ram[0] == first_page && pages._live == full_count);
    assert(!static_cast<unsigned char*>(map(&pages, first_page))[0]);
    assert(static_cast<unsigned char*>(map(&pages, memory.ram[1]))[0] == 0x5a);
#else
    assert(!fwm_cpp_warm_reset(&memory, code, sizeof code));
    assert(info().phase == fwm_cpp_retained && info().generation == 2);
#endif

    checks._release = true;
    pages._fail_release = 1;
    assert(!fwm_cpp_release(&memory) && pages._live == 1);
    assert(pages._releases == released_before + full_count);
    assert(info().phase == fwm_cpp_failed && info().published);
    assert(memory.ram[0] == first_page && !memory.prepared && !memory.eptp);
    assert(!fwm_cpp_can_reset(&memory, false) && !fwm_cpp_can_reset(&memory, true));
    assert(!fwm_cpp_publish(&memory) && !fwm_cpp_retain(&memory));
    assert(registered_service->drain(registered_context) != 0);
    pages._fail_release = 0;
    assert(fwm_cpp_release(&memory) && !pages._live && !info().published);
    const unsigned releases_after = pages._releases;
    assert(fwm_cpp_release(&memory) && pages._releases == releases_after);
    assert(registered_service->drain(registered_context) == 0);
    assert(checks._reentry_checks >= 5);

    // A violated allocator contract remains quarantined. Even a positive
    // external stop callback cannot authorize guessed ownership reclamation.
    reset_allocator();
    pages._duplicate_at = 2;
    assert(!fwm_cpp_prepare(&memory, &allocation, code, sizeof code, vars, sizeof vars, 36));
    assert(info().phase == fwm_cpp_quarantined && memory.quarantined && pages._live == 1);
    assert(!fwm_cpp_release(&memory) && !fwm_cpp_can_reset(&memory, false));
    assert(!pages._releases && registered_service->drain(registered_context) != 0);
    // Process teardown owns the mock allocation; no production reclamation is
    // asserted for the quarantined final case.
    std::puts("memory_lifecycle: original bank, hv service, partial cleanup, publication gates, retained reset and quarantine PASS");
}
