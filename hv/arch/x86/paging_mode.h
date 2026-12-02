#ifndef SYLE_HV_X86_PAGING_MODE_H
#define SYLE_HV_X86_PAGING_MODE_H
#include "code_segment.h"
/* Supported four-level paging profiles, not a general segment validator. */
enum x86_paging_code_profile {
 X86_PAGING_KERNEL64,
 X86_PAGING_FLAT64,
 X86_PAGING_FLAT64_USER32
};
/* Trusted host policy: build from implemented capabilities, never from
 * Guest-supplied masks. Page-table permissions are checked by the walker. */
struct x86_paging_mode_policy {
 uint64_t cr4_allowed,page_mask,cr0_optional,efer_optional;
 enum x86_paging_code_profile code;
};
static inline bool x86_paging_mode_allowed(const struct x86_paging_mode_policy *p,
 uint64_t cr0,uint64_t cr3,uint64_t cr4,uint64_t efer,
 uint64_t cs_base,uint16_t selector,uint32_t rights){
 if(!p||(cr0&0x80000031)!=0x80000031||
    (cr0&~(UINT64_C(0x8005003b)|p->cr0_optional))||
    !(cr4&32)||(cr4&~p->cr4_allowed)||
    (efer&~p->efer_optional)!=0x500||
    (cr3&~(p->page_mask|0x18))||cs_base||!selector)return false;
 if(p->code==X86_PAGING_KERNEL64)
  return !(selector&7)&&(rights&~1u)==0xa09a;
 if(p->code!=X86_PAGING_FLAT64&&p->code!=X86_PAGING_FLAT64_USER32)return false;
 if(!(selector&7))return (rights&~0x8001u)==0x209a;
 if((selector&7)!=3)return false;
 if(p->code==X86_PAGING_FLAT64)return (rights&~1u)==0xa0fa;
 return (rights&~0x8001u)==0x20fa||x86_flat_user32_cs(selector,rights);
}
#endif
