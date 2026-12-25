#include <stdint.h>
extern "C" {
    int paging_test_context(void);
    void paging_test_flush(void);
    uint64_t paging_test_cr3(void);
    uint64_t paging_test_cr4(void);
    uint64_t paging_test_pat(void);
}

#define PAGING_HOST_TEST
#define pmm_alloc_page_below test_table_allocate
#define pmm_address_limit test_physical_limit
#include "../../krnl/paging/paging.cpp"
#undef pmm_alloc_page_below
#undef pmm_address_limit

extern "C" uint64_t test_root() { return root = new_table(); }
extern "C" uint64_t *entry_at(uint64_t va, int create, int shift) { return entry(va, create, shift); }
