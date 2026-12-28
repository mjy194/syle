#ifndef SYLE_MEMORY_H
#define SYLE_MEMORY_H
#include <stdint.h>
#include "../../include/syle/boot.h"
#define PMM_PAGE_SIZE UINT64_C(4096)
#define PMM_DIRECT_MAP_LIMIT (UINT64_C(1) << 47)
#define PMM_MAX_RANGES 4096u
#define PMM_MAX_DESCRIPTORS 1024u
struct pmm_stats {
    uint64_t usable_pages;
    uint64_t free_pages;
    uint64_t allocated_pages;
};
#ifdef __cplusplus
extern "C" {
#endif
/* Bootstrap CPU only, interrupts disabled. Initialization is fail-closed;
 * reinitialization is refused while live. Input records must be readable. */
int pmm_init(const struct syle_boot_info *boot);
uint64_t pmm_address_limit(void);
uint64_t pmm_alloc_page(void);
uint64_t pmm_alloc_page_below(uint64_t limit);
uint64_t pmm_alloc_page_above(uint64_t min);
uint64_t pmm_alloc_page_between(uint64_t min, uint64_t limit);
int pmm_free_page(uint64_t address);
struct pmm_stats pmm_get_stats(void);
#ifdef __cplusplus
}
#endif
#endif
