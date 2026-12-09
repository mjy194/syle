#include "../../../hv/firmware_accessed_cas.h"
#include "vmem_ad.hpp"

fwd_cas_result faa_atomic_cas(uint64_t *p, uint64_t expected, uint64_t desired) {
    return syle::vmem_cas_pte_bit<UINT64_C(0x20)>(p, expected, desired) ? FWD_CAS_OK : FWD_CAS_CONFLICT;
}
