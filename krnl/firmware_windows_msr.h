#ifndef SYLE_WINDOWS_MSR_H
#define SYLE_WINDOWS_MSR_H
#include <stdbool.h>
#include <stdint.h>

/* Guest physical address width exposed by CPUID and the MTRR model. */
#ifdef SYLE_WINDOWS_RAM_4G
#define WIN_PHYS_BITS 36u
#else
#define WIN_PHYS_BITS 32u
#endif
#define WIN_PHYS_PAGE_MASK (((UINT64_C(1)<<WIN_PHYS_BITS)-1)&~UINT64_C(4095))
struct win_cpu_msrs {
 uint64_t ranges[16], fixed[11], default_type;
 uint64_t machine_status, bank_control[4];
};

static inline bool win_memtype(uint64_t type){
 return type==0||type==1||type==4||type==5||type==6;
}

static inline bool win_types(uint64_t value,bool pat){
 for(unsigned i=0;i<8;i++,value>>=8){
  unsigned type=value&255;
  if(!win_memtype(type)&&!(pat&&type==7))return false;
 }
 return true;
}

static inline unsigned win_mtrr_type(const struct win_cpu_msrs *cpu,uint64_t addr){
 if(!(cpu->default_type&0x800))return 0;
 if((cpu->default_type&0x400)&&addr<0x100000){
  unsigned reg,byte;
  if(addr<0x80000){
   reg=0;
   byte=addr>>16;
  }else if(addr<0xc0000){
   reg=1+((addr-0x80000)>>17);
   byte=(addr>>14)&7;
  }else{
   reg=3+((addr-0xc0000)>>15);
   byte=(addr>>12)&7;
  }
  return (cpu->fixed[reg]>>(8*byte))&255;
 }
 unsigned types=0;
 for(unsigned i=0;i<16;i+=2){
  uint64_t mask=cpu->ranges[i+1];
  if((mask&0x800)&&!((cpu->ranges[i]^addr)&mask&WIN_PHYS_PAGE_MASK))
   types|=1u<<(cpu->ranges[i]&255);
 }
 if(!types)return cpu->default_type&255;
 if(types==((1u<<4)|(1u<<6)))return 4;
 /* UC dominates. Undefined combinations are conservatively treated as UC. */
 if(types&(types-1))return 0;
 return (unsigned)__builtin_ctz(types);
}

enum win_msr_result { WIN_MSR_UNKNOWN, WIN_MSR_VALID, WIN_MSR_INVALID };

static inline enum win_msr_result win_model_msr(struct win_cpu_msrs *cpu,
 uint32_t id,bool write,uint64_t *value){
 uint64_t *slot;
 if(id==0x1a0){
  /* Fast strings enabled, PEBS and BTS unavailable. */
  if(write&&*value!=0x1801)return WIN_MSR_INVALID;
  *value=0x1801;return WIN_MSR_VALID;
 }
 if(id==0xfe||id==0x179){
  if(write)return WIN_MSR_INVALID;
  /* MTRRCAP has eight variable ranges, fixed ranges and WC. MCG_CAP
   * has four virtual banks and no optional global control register. */
  *value=id==0xfe?0x508:4;
  return WIN_MSR_VALID;
 }
 if(id>=0x200&&id<=0x20f){
  slot=&cpu->ranges[id-0x200];
  if(write){
   if(*value>>WIN_PHYS_BITS)return WIN_MSR_INVALID;
   if(id&1){
    if(*value&0x7ff)return WIN_MSR_INVALID;
   }else if((*value&0xf00)||!win_memtype(*value&255))return WIN_MSR_INVALID;
  }
 }else if(id==0x250||id==0x258||id==0x259||(id>=0x268&&id<=0x26f)){
  unsigned reg=id==0x250?0:id<0x260?id-0x257:id-0x265;
  slot=&cpu->fixed[reg];
  if(write&&!win_types(*value,false))return WIN_MSR_INVALID;
 }else if(id==0x2ff){
  slot=&cpu->default_type;
  if(write&&((*value&~UINT64_C(0xcff))||!win_memtype(*value&255)))return WIN_MSR_INVALID;
 }else if(id==0x17a){
  slot=&cpu->machine_status;
  if(write&&*value)return WIN_MSR_INVALID;
 }else if(id>=0x400&&id<0x410){
  /* There is no physical error source. Bank status can only be cleared. */
  if(id&3){
   if(write&&((id&3)!=1||*value))return WIN_MSR_INVALID;
   *value=0;
   return WIN_MSR_VALID;
  }
  slot=&cpu->bank_control[(id-0x400)/4];
 }else return WIN_MSR_UNKNOWN;
 if(write)*slot=*value;
 else *value=*slot;
 return WIN_MSR_VALID;
}
#endif
