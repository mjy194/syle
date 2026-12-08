#include "../../../hv/firmware_accessed_cas.h"

fwd_cas_result faa_atomic_cas(uint64_t *p, uint64_t expected, uint64_t desired) {
    if (!p || (reinterpret_cast<uintptr_t>(p) & 7u) || (expected & 0x20u) || desired != (expected | UINT64_C(0x20)))
        return FWD_CAS_CONFLICT;
    return __atomic_compare_exchange_n(p, &expected, desired, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)
               ? FWD_CAS_OK
               : FWD_CAS_CONFLICT;
}
