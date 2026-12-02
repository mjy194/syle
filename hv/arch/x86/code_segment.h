#ifndef SYLE_HV_X86_CODE_SEGMENT_H
#define SYLE_HV_X86_CODE_SEGMENT_H
#include <stdbool.h>
#include <stdint.h>
/* Recognize the supported flat, present DPL3 code profile: D=1, L=0,
 * G=1, with either accessed-bit value. This is a descriptor predicate,
 * not proof of compatibility mode or full segment validity. The caller
 * separately checks IA-32e mode, CS base/limit and execution permissions. */
static inline bool x86_flat_user32_cs(uint64_t selector,uint64_t rights){
 return selector<=UINT16_MAX&&(selector&7)==3&&(rights&~UINT64_C(1))==0xc0fa;
}
/* After mode/segment admission, apply the supported user32 IP wrap.
 * Other admitted code profiles retain their full-width next IP. */
static inline uint64_t x86_flat_user_next_ip(uint64_t selector,uint64_t rights,uint64_t next){
 return x86_flat_user32_cs(selector,rights)?(uint32_t)next:next;
}
#endif
