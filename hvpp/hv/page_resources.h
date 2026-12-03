#ifndef SYLE_HV_PAGE_RESOURCES_H
#define SYLE_HV_PAGE_RESOURCES_H
#include <stdbool.h>
#include <stdint.h>

#include "../../hv/memory/ops.h"

#ifdef __cplusplus
    extern "C" {
#endif

    /* Resident zero-initialized open-addressed storage: exactly 2^hash_bits slots.
     * Caller serializes all accesses and rebuilds from retained ownership tokens
     * after partial frees; individual keys must not be removed from probe chains. */
    bool hv_page_contains(const uint64_t *, unsigned hash_bits, uint64_t page);
    bool hv_page_record(uint64_t *, unsigned hash_bits, uint64_t page);
    void *hv_page_map(const struct sg_memory_ops *, uint64_t page);
    /* slot must be empty. Invalid/duplicate tokens are quarantined before WB/map.
     * A valid token is published to slot before WB/map can fail. No implicit free. */
    void *hv_page_allocate(const struct sg_memory_ops *, unsigned physical_bits, uint64_t *, unsigned hash_bits,
                           bool *quarantined, uint64_t *rejected_token, uint64_t *slot);
    /* Baseline readable 4K/2M EPT leaf, with explicit permissions and memory type.
     * Execute-only and advanced EPT controls are outside this interface. Failure
     * leaves output unchanged. Caller checks capabilities and performs invalidation. */
    bool hv_ept_leaf(uint64_t address, unsigned physical_bits, unsigned page_shift, unsigned permissions,
                     unsigned memory_type, uint64_t *entry);
#ifdef __cplusplus
    }
#endif

#endif
