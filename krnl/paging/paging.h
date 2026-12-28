#ifndef SYLE_PAGING_H
#define SYLE_PAGING_H
#include <stddef.h>
#include <stdint.h>
#include "../../include/syle/boot.h"
#ifdef __cplusplus
extern "C" {
#endif
void paging_init(const struct syle_boot_info *boot);
void *paging_phys_to_virt(uint64_t physical);
void *paging_map_mmio(uint64_t physical, size_t size);
int paging_page_rw_wb(uint64_t physical);
#ifdef __cplusplus
}
#endif
#endif
