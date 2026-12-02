#ifndef SYLE_GUEST_MMIO_STRING_H
#define SYLE_GUEST_MMIO_STRING_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
/* One REP MOVS element per exit. No address-size or segment overrides. */
struct guest_mmio_string {uint64_t source,dest,next_source,next_dest,count,next_rip;unsigned width;};
static inline bool gms_address(uint64_t a,unsigned width){
 return (a<=UINT64_C(0x7fffffffffff)||a>=UINT64_C(0xffff800000000000))&&
        a<=UINT64_MAX-(width-1)&&(a&4095)<=4096-width;
}
static inline bool guest_mmio_string_decode(const uint8_t *b,size_t n,uint64_t rip,
 const uint64_t regs[16],uint64_t flags,struct guest_mmio_string *out){
 if(!b||!regs||!out||n<2||b[0]!=0xf3||!regs[1])return false;
 size_t p=1;unsigned width=4;
 if(b[p]==0x66){width=2;if(++p>=n)return false;}
 else if(b[p]==0x48){width=8;if(++p>=n)return false;}
 if(b[p]==0xa4){if(p!=1)return false;width=1;}
 else if(b[p]!=0xa5)return false;
 ++p;
 if(!gms_address(rip,1)||rip>UINT64_MAX-p||!gms_address(rip+p,1)||
    !gms_address(regs[6],width)||!gms_address(regs[7],width))return false;
 uint64_t delta=(flags&0x400)?UINT64_C(0)-width:(uint64_t)width;
 *out=(struct guest_mmio_string){regs[6],regs[7],regs[6]+delta,regs[7]+delta,
  regs[1]-1,regs[1]==1?rip+p:rip,width};
 return true;
}
#endif
