#include "execution_sync.h"

bool syle_execution_quiescent(const syle_execution_sync *sync, const void *vm, const firmware_memory *memory) {
    if (!sync || vm != sync->vm || memory != sync->memory || sync->armed_rip || sync->bsp_dirty)
        return false;
    if (!sync->controller_ready || !sync->controller_ready(sync->ctx))
        return false;
    for (unsigned i = 0; i < sync->host_aps; ++i) {
        if (!sync->host_ap_ready || !sync->host_ap_ready(sync->ctx, i))
            return false;
    }
    for (unsigned i = 0; i < sync->guest_aps; ++i) {
        if (!sync->guest_ap_dirty || sync->guest_ap_dirty(sync->ctx, i))
            return false;
    }
    return true;
}

bool syle_execution_invalidate(const syle_execution_sync *sync, const void *vm, const firmware_memory *memory,
                               uint64_t root) {
    return syle_execution_quiescent(sync, vm, memory) && root == sync->eptp && sync->invalidate &&
           sync->invalidate(sync->ctx, root);
}

enum fwd_cas_result syle_vmem_dirty_cas(void *, uint64_t *entry, uint64_t expected, uint64_t desired) {
    if (!entry || (reinterpret_cast<uintptr_t>(entry) & 7u) || (expected & 0x40u) ||
        desired != (expected | UINT64_C(0x40)))
        return FWD_CAS_CONFLICT;
    return __atomic_compare_exchange_n(entry, &expected, desired, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)
               ? FWD_CAS_OK
               : FWD_CAS_CONFLICT;
}

enum fwd_cas_result syle_vmem_accessed_cas(void *, uint64_t *entry, uint64_t expected, uint64_t desired) {
    if (!entry || (reinterpret_cast<uintptr_t>(entry) & 7u) || (expected & 0x20u) ||
        desired != (expected | UINT64_C(0x20)))
        return FWD_CAS_CONFLICT;
    return __atomic_compare_exchange_n(entry, &expected, desired, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)
               ? FWD_CAS_OK
               : FWD_CAS_CONFLICT;
}

bool syle_vmem_cache_barrier(void *) {
    __asm__ volatile("mfence" ::: "memory");
    return true;
}
