#ifndef SYLE_FIRMWARE_MEMORY_H
#define SYLE_FIRMWARE_MEMORY_H
#include "firmware_layout.h"
#include <stddef.h>
#include "memory/ops.h"
#include "../hvpp/hv/vmx/ept_tables.h"
#ifdef __cplusplus
extern "C" {
#endif
#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_FWM_EXTENDED_MEMORY)
#define SYLE_FWM_HAS_WIN_MSRS 1
#include "firmware_windows_msr.h"
#define FWM_RAM_MIB 1024u
#if defined(SYLE_WINDOWS_RAM_4G) || defined(SYLE_FWM_HIGH_MEMORY)
#define FWM_HIGH_GIB 3u
#define FWM_HASH_BITS 21u
#else
#define FWM_HASH_BITS 19u
#endif
#else
#define FWM_HASH_BITS 16u
#ifdef SYLE_RUNTIME_SMP
#define FWM_RAM_MIB 192u
#else
#define FWM_RAM_MIB 128u
#endif
#endif
#define FWM_RAM_SIZE (FWM_RAM_MIB*1024u*1024u)
#ifndef FWM_HIGH_GIB
#define FWM_HIGH_GIB 0u
#endif
#define FWM_HIGH_BYTES (FWM_HIGH_GIB * UINT64_C(0x40000000))
#define FWM_TOTAL_BYTES (FWM_RAM_SIZE + FWM_HIGH_BYTES)
#define FWM_RAM_PAGES (FWM_TOTAL_BYTES/4096u)
static inline bool fwm_ram_range(uint64_t addr,uint64_t size){
 if(addr<FWM_RAM_SIZE)return size&&size<=FWM_RAM_SIZE-addr;
 return size && addr>=FWL_TOP && addr<FWL_TOP+FWM_HIGH_BYTES && size<=FWL_TOP+FWM_HIGH_BYTES-addr;
}
/* Call only after checking the full GPA range. */
static inline uint64_t fwm_ram_index(uint64_t addr){
 return (addr<FWL_TOP?addr:addr-FWL_TOP+FWM_RAM_SIZE)/4096;
}
static inline uint64_t fwm_page_gpa(unsigned page){
 uint64_t off=(uint64_t)page*4096;
 return off<FWM_RAM_SIZE?off:FWL_TOP+off-FWM_RAM_SIZE;
}
#define FWM_FLASH_MAX (4u*1024u*1024u)
#define FWM_FLASH_PAGES (FWM_FLASH_MAX/4096u)
#define FWM_RAM_TABLES (FWM_RAM_PAGES/512u)
#define FWM_FLASH_TABLE_START (4u+FWM_RAM_TABLES)
#define FWM_TABLE_PAGES (FWM_FLASH_TABLE_START+2u+FWM_HIGH_GIB)
#define FWM_HASH_SLOTS (1u<<FWM_HASH_BITS)
/* Fresh zeroed, static/heap object only. No VMX is executed.
 * Allocator/map/writeback callbacks remain trusted: unique exclusively-owned
 * pages, stable private mappings and WB proof, with callbacks alive until all
 * releases succeed. Image buffers and callbacks must remain immutable and
 * disjoint from allocated backing throughout prepare. Duplicate/invalid tokens
 * are caught before map/mutation and quarantine the context; automatic
 * release then refuses to guess
 * ownership. rejected_token is diagnostic, not an additional owned allocation.
 */
#define FWM_MAX_MMIO_BARS 96u
#define FWM_MMIO_HIGH_PDS 32u
struct fwm_mmio_hole { uint64_t offset,size; };
struct fwm_mmio_bar {
 uint64_t gpa,hpa;
 size_t size;
 bool large;
};
/* Layout adapter hooks. A managed bank delegates mapping to its bound vmem;
 * standalone layout fixtures use the table walker directly. */
struct fwm_address_space {
 void *context;
 bool (*map_bar)(void *,unsigned,uint64_t,uint64_t,size_t,const struct fwm_mmio_hole *,bool,bool);
 bool (*unmap_bar)(void *,unsigned);
 bool (*update_types)(void *);
};
struct fmm_paging_policy;
struct firmware_memory {
 /* Borrowed immutable VM policies, attached after prepare; retained on
  * partial release and cleared only after complete release. */
 const struct fmm_paging_policy *paging_policy,*startup_paging_policy;
#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_FWM_EXTENDED_MEMORY)
 struct win_cpu_msrs win_msrs;
#endif
 struct sg_memory_ops owner;
 struct fwm_address_space address_space;
 uint64_t ram[FWM_RAM_PAGES],flash[FWM_FLASH_PAGES],tables[FWM_TABLE_PAGES];
 uint64_t owned_hash[FWM_HASH_SLOTS];
 struct fwl_plan layout;
 uint64_t eptp,rejected_token;
 uint64_t mmio_pd_page;
 uint64_t mmio_high_pd_pages[FWM_MMIO_HIGH_PDS];
 uint64_t mmio_pt_pages[FWM_MAX_MMIO_BARS];
 unsigned mmio_pt_count;
 struct fwm_mmio_bar mmio_bars[FWM_MAX_MMIO_BARS];
 unsigned flash_pages,physical_bits;
 bool prepared,quarantined;
};
static inline uint64_t fwm_leaf_type(const struct firmware_memory*m,uint64_t gpa){
#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_FWM_EXTENDED_MEMORY)
 return (uint64_t)win_mtrr_type(&m->win_msrs,gpa)<<3;
#else
 (void)m;(void)gpa;return 6u<<3;
#endif
}
/* Check build support before starting a warm reset transaction. */
bool fwm_warm_reset_supported(void);
bool fwm_warm_reset(struct firmware_memory *,const uint8_t *code,size_t size);
#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_FWM_EXTENDED_MEMORY)
bool fwm_update_types(struct firmware_memory*);
#endif
bool fwm_unmap_mmio_bar(struct firmware_memory*,unsigned slot);
bool fwm_map_mmio_bar(struct firmware_memory*,unsigned slot,uint64_t gpa,uint64_t hpa,size_t size);
bool fwm_map_mmio_bar_filtered(struct firmware_memory*,unsigned slot,uint64_t gpa,uint64_t hpa,size_t size,
                             const struct fwm_mmio_hole holes[2]);
bool fwm_map_mmio_bar_large(struct firmware_memory*,unsigned slot,uint64_t gpa,uint64_t hpa,size_t size,bool wc);
struct hv_ept_pages fwm_table_pages(struct firmware_memory*);
bool fwm_prepare_backing(struct firmware_memory*,const struct sg_memory_ops*,
 const void*code,size_t code_size,const void*vars,size_t vars_size,unsigned physical_bits);
bool fwm_prepare(struct firmware_memory*,const struct sg_memory_ops*,
 const void*code,size_t code_size,const void*vars,size_t vars_size,unsigned physical_bits);
/* All backing owned by this instance, including EPT tables. Exact aligned
 * physical-page query; does not accept an interior byte pointer. */
bool fwm_owned_page(const struct firmware_memory*,uint64_t);
/* Access only low RAM, never CODE/VARS/MMIO. Whole range checked before copying.
 * Callback map failure can make writes partial; caller must fail-stop. */
bool fwm_read_ram(struct firmware_memory*,uint64_t,void*,size_t);
bool fwm_write_ram(struct firmware_memory*,uint64_t,const void*,size_t);
/* If ever installed, caller MUST prove VMCLEAR/INVEPT complete and no
 * vCPU/device references remain. Physical VMX sessions may remain owned. Partial release retains exact tokens for
 * retry. No automatic reclamation of quarantined allocator violations. */
bool fwm_release(struct firmware_memory*);
#ifdef __cplusplus
}
#endif
#endif
