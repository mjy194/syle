#ifndef SYLE_HV_EPT_TABLES_H
#define SYLE_HV_EPT_TABLES_H
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
    extern "C" {
#endif

    /* Trusted resident page provider. allocate records every token, even when a
     * later map fails; pages must be unique, private, aligned, WB and zeroed.
     * level is the allocated table's level (4=root, 1=PT); GPA is a placement hint.
     * All mappings/ownership and callbacks remain stable while walking/editing.
     * Caller excludes execution and serializes edits, then invalidates all CPUs.
     * No table is freed by these operations, including on partial failure. */
    struct hv_ept_pages {
            void *context;
            uint64_t (*allocate)(void *, unsigned level, uint64_t gpa);
            uint64_t *(*map)(void *, uint64_t page);
            bool (*owns)(void *, uint64_t page);
    };

    struct hv_ept_view {
            struct hv_ept_pages pages;
            uint64_t root;
            unsigned physical_bits;
            bool large_pages;
    };

    enum hv_ept_result { HV_EPT_OK, HV_EPT_INVALID, HV_EPT_CONFLICT, HV_EPT_ABSENT, HV_EPT_RESOURCE, HV_EPT_CORRUPT };

    struct hv_ept_mapping {
            uint64_t hpa;
            unsigned page_shift, permissions, memory_type;
    };
    enum hv_ept_result hv_ept_map(struct hv_ept_view *, uint64_t gpa, uint64_t hpa, uint64_t size, unsigned permissions,
                                  unsigned type, bool large);
    enum hv_ept_result hv_ept_unmap(struct hv_ept_view *, uint64_t gpa, uint64_t size);
    enum hv_ept_result hv_ept_protect(struct hv_ept_view *, uint64_t gpa, uint64_t size, unsigned permissions);
    enum hv_ept_result hv_ept_retype(struct hv_ept_view *, uint64_t gpa, uint64_t size, unsigned type);
    enum hv_ept_result hv_ept_query(const struct hv_ept_view *, uint64_t gpa, struct hv_ept_mapping *);
#ifdef __cplusplus
    }
#endif

#endif
