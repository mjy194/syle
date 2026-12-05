#include "firmware_mmio_memory.h"
#include "firmware_cpu_mode.h"
#ifdef SYLE_WINDOWS_GUEST
#include "pci_mmio_window.h"
_Static_assert(UINT64_C(0x100000000)+FWM_HIGH_BYTES<=PCI_MMIO64_BASE,"PCI aperture overlaps RAM");
#endif
/* Only separately admitted IRQ DE profile; default binary mask unchanged. */
#ifdef SYLE_FIRMWARE_BOOT_LINUX
#define FMM_CR4_ALLOWED (UINT64_C(0x26f8)|FCM_PCE|FCM_EXTRA)
#elif defined(SYLE_FMM_DE_CONFIG)
#define FMM_CR4_ALLOWED UINT64_C(0x2668)
#else
#define FMM_CR4_ALLOWED UINT64_C(0x2660)
#endif
#ifdef SYLE_WINDOWS_GUEST
#define FMM_PAGE_MASK WIN_PHYS_PAGE_MASK
#else
#define FMM_PAGE_MASK UINT64_C(0xfffff000)
#endif
#ifdef SYLE_WINDOWS_GUEST
/* Address bits above the guest MAXPHYADDR through bit 51 are reserved.
 * Bits 62:52 are ignored with protection keys disabled. */
#define FMM_RESERVED_ADDRESS_BITS (UINT64_C(0x000ffffffffff000)&~WIN_PHYS_PAGE_MASK)
#else
#define FMM_RESERVED_ADDRESS_BITS UINT64_C(0x7fffffff00000000)
#endif
struct fmm_paging_policy fmm_profile_policy(bool startup_cache_state){
 (void)startup_cache_state;
 struct x86_paging_mode_policy policy={
  .cr4_allowed=FMM_CR4_ALLOWED,.page_mask=FMM_PAGE_MASK,
#ifdef SYLE_WINDOWS_GUEST
  .cr0_optional=UINT64_C(0x60000000),.efer_optional=0x801,
#else
  .cr0_optional=startup_cache_state?UINT64_C(0x60000000):0,
#ifdef SYLE_FIRMWARE_BOOT_LINUX
  .efer_optional=1,
#endif
#endif
#ifdef SYLE_FIRMWARE_BOOT_LINUX
#ifdef SYLE_WINDOWS_GUEST
  .code=X86_PAGING_FLAT64_USER32
#else
  .code=X86_PAGING_FLAT64
#endif
#else
  .code=X86_PAGING_KERNEL64
#endif
 };
 return (struct fmm_paging_policy){policy,FMM_RESERVED_ADDRESS_BITS};
}
bool fmm_profile_allow_mmio64(void){
#ifdef SYLE_WINDOWS_GUEST
 return true;
#else
 return false;
#endif
}
