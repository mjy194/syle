#ifndef SYLE_FIRMWARE_MEMORY_H
#define SYLE_FIRMWARE_MEMORY_H
#include "firmware_layout.h"
#include "simple_guest.h"
#ifdef SYLE_M2_WINDOWS
#include "firmware_windows_msr.h"
#define FWM_RAM_MIB 1024u
#define FWM_HASH_BITS 19u
#else
#define FWM_HASH_BITS 16u
#ifdef SYLE_M2_RUNTIME_SMP
#define FWM_RAM_MIB 192u
#else
#define FWM_RAM_MIB 128u
#endif
#endif
#define FWM_RAM_SIZE (FWM_RAM_MIB*1024u*1024u)
#define FWM_RAM_PAGES (FWM_RAM_SIZE/4096u)
#define FWM_FLASH_MAX (4u*1024u*1024u)
#define FWM_FLASH_PAGES (FWM_FLASH_MAX/4096u)
#define FWM_RAM_TABLES (FWM_RAM_PAGES/512u)
#define FWM_FLASH_TABLE_START (4u+FWM_RAM_TABLES)
#define FWM_TABLE_PAGES (FWM_FLASH_TABLE_START+2u)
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
struct firmware_memory {
#ifdef SYLE_M2_WINDOWS
 struct win_cpu_msrs win_msrs;
#endif
 struct sg_memory_ops owner;
 uint64_t ram[FWM_RAM_PAGES],flash[FWM_FLASH_PAGES],tables[FWM_TABLE_PAGES];
 uint64_t owned_hash[FWM_HASH_SLOTS];
 struct fwl_plan layout;
 uint64_t eptp,rejected_token;
 unsigned flash_pages,physical_bits;
 bool prepared,quarantined;
};
static inline uint64_t fwm_leaf_type(const struct firmware_memory*m,uint64_t gpa){
#ifdef SYLE_M2_WINDOWS
 return (uint64_t)win_mtrr_type(&m->win_msrs,gpa)<<3;
#else
 (void)m;(void)gpa;return 6u<<3;
#endif
}
#ifdef SYLE_M2_WINDOWS
bool fwm_update_types(struct firmware_memory*);
#endif
bool fwm_prepare(struct firmware_memory*,const struct sg_memory_ops*,
 const void*code,size_t code_size,const void*vars,size_t vars_size,unsigned physical_bits);
/* All backing owned by this instance, including EPT tables. Exact aligned
 * physical-page query; does not accept an interior byte pointer. */
bool fwm_owned_page(const struct firmware_memory*,uint64_t);
/* Access only low RAM, never CODE/VARS/MMIO. Whole range checked before copying.
 * Callback map failure can make writes partial; caller must fail-stop. */
bool fwm_read_ram(struct firmware_memory*,uint64_t,void*,size_t);
bool fwm_write_ram(struct firmware_memory*,uint64_t,const void*,size_t);
/* If ever installed, caller MUST prove VMCLEAR, INVEPT and VMXOFF complete and
 * no vCPU/device references remain. Partial release retains exact tokens for
 * retry. No automatic reclamation of quarantined allocator violations. */
bool fwm_release(struct firmware_memory*);
#endif
