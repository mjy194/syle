#ifndef SYLE_KRNL_DEVICES_MEM_BRIDGE_H
#define SYLE_KRNL_DEVICES_MEM_BRIDGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Internal C11 driver bridge to krnl::mem / krnl::mem::pgt (implemented in krnl/devices/dev.cpp). */
uint64_t krnl_dev_alloc_page(void);
uint64_t krnl_dev_alloc_page_below(uint64_t limit);
int krnl_dev_free_page(uint64_t pa);
void *krnl_dev_phys_to_virt(uint64_t pa);
void *krnl_dev_map_mmio(uint64_t pa, size_t size);
int krnl_dev_page_rw_wb(uint64_t pa);

#ifdef __cplusplus
}
#endif

#endif /* SYLE_KRNL_DEVICES_MEM_BRIDGE_H */
