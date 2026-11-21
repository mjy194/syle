#ifndef SYLE_FIRMWARE_WINDOWS_CS_H
#define SYLE_FIRMWARE_WINDOWS_CS_H
#include <stdbool.h>
#include <stdint.h>
/* Flat, present DPL3 code, D=1, L=0, G=1; the accessed bit may vary. */
static inline bool win_compat_cs(uint64_t selector,uint64_t rights){
 return selector<=UINT16_MAX&&(selector&7)==3&&(rights&~UINT64_C(1))==0xc0fa;
}
static inline uint64_t win_next_ip(uint64_t selector,uint64_t rights,uint64_t next){
 return win_compat_cs(selector,rights)?(uint32_t)next:next;
}
#endif
