#include "linux_host_clock_hv.h"
extern bool lvn_read_clock_reference(uint64_t*);
extern void log_text(const char*);
extern void log_hex(uint64_t);
static struct lhch_context context;
static bool cpuid(void*p,uint32_t leaf,uint32_t r[4]){(void)p;__asm__ volatile("cpuid":"=a"(r[0]),"=b"(r[1]),"=c"(r[2]),"=d"(r[3]):"a"(leaf),"c"(0));return true;}
static bool reference(void*p,uint64_t*v){(void)p;return lvn_read_clock_reference(v);}

/* Bare-metal / non-Hv#1 fallback: Invariant TSC calibrated by CPUID.15H
 * (or CPUID.16H base MHz when crystal frequency is omitted). */
static struct {
 uint64_t scale;
 uint64_t last;
 bool active;
} native_tsc_clock;

static uint64_t rdtsc_serial(void){
 uint32_t a,d;
 __asm__ volatile("lfence; rdtsc; lfence":"=a"(a),"=d"(d)::"memory");
 return ((uint64_t)d<<32)|a;
}

static bool native_tsc_sample(void *p,struct lhc_sample *out){
 (void)p;
 if(!out||!native_tsc_clock.active||!native_tsc_clock.scale)return false;
 uint64_t raw=rdtsc_serial();
 uint64_t ticks=(uint64_t)(((__uint128_t)raw*native_tsc_clock.scale)>>64);
 if(ticks<native_tsc_clock.last)ticks=native_tsc_clock.last;
 native_tsc_clock.last=ticks;
 *out=(struct lhc_sample){ticks,1,0};
 return true;
}

static bool native_tsc_admit(struct lhcr_source *out){
 uint32_t r[4];
 cpuid(0,0,r);
 uint32_t max_basic=r[0];
 cpuid(0,0x80000000u,r);
 if(r[0]<0x80000007u)return false;
 cpuid(0,0x80000007u,r);
 if(!(r[3]&(1u<<8)))return false; /* Invariant TSC required */

 uint64_t tsc_hz=0;
 if(max_basic>=0x15u){
  cpuid(0,0x15u,r);
  uint32_t denom=r[0],numer=r[1],crystal=r[2];
  if(denom&&numer&&crystal){
   tsc_hz=((uint64_t)crystal*(uint64_t)numer)/denom;
  }
 }
 if(!tsc_hz&&max_basic>=0x16u){
  cpuid(0,0x16u,r);
  uint32_t base_mhz=r[0]&0xffffu;
  if(base_mhz)tsc_hz=(uint64_t)base_mhz*UINT64_C(1000000);
 }
 if(!tsc_hz){
  cpuid(0,1u,r);
  if(r[2]&(1u<<31)){
   cpuid(0,0x40000000u,r);
   if(r[0]>=0x40000010u&&r[0]<0x40000100u){
    cpuid(0,0x40000010u,r);
    if(r[0])tsc_hz=(uint64_t)r[0]*UINT64_C(1000);
   }
  }
 }
 if(tsc_hz<=UINT64_C(10000000))return false;

 /* Convert raw TSC to 10 MHz ticks using 64 fractional bits (same format as Hv TSC page).
  * Since tsc_hz > 10,000,000, ((10,000,000 << 64) / tsc_hz) fits in 64 bits via divq. */
 uint64_t scale=0,rem=0;
 __asm__ volatile("divq %2"
                  :"=a"(scale),"=d"(rem)
                  :"r"(tsc_hz),"a"(UINT64_C(0)),"d"(UINT64_C(10000000)));
 (void)rem;
 if(!scale)return false;

 native_tsc_clock.scale=scale;
 native_tsc_clock.last=0;
 native_tsc_clock.active=true;
 struct lhc_sample first;
 if(!native_tsc_sample(0,&first)){native_tsc_clock.active=false;return false;}

 *out=(struct lhcr_source){
  .ctx=&native_tsc_clock,
  .sample=native_tsc_sample,
  .properties={
   .hz=UINT64_C(10000000),
   .epoch=1,
   .cpu=0,
   .verified=true,
   .invariant=true,
  },
  .max_gap=UINT64_C(600000000),
 };
 log_text("HOST_CLOCK bare-metal CPUID.15H Invariant TSC hz=");log_hex(tsc_hz);
 log_text(" scale=");log_hex(scale);log_text("\n");
 return true;
}

bool linux_host_clock_native_tsc_scale(uint64_t *scale_out){
 if(!native_tsc_clock.active||!native_tsc_clock.scale)return false;
 if(scale_out)*scale_out=native_tsc_clock.scale;
 return true;
}

bool linux_host_clock_native_source(struct lhcr_source*out){
 native_tsc_clock.active=false;
 native_tsc_clock.scale=0;
 native_tsc_clock.last=0;
 const struct lhch_ops ops={0,cpuid,reference};
 if(lhch_admit(&context,&ops,1,out)){
  log_text("HOST_CLOCK experimental Hv#1 reference-counter hz=");log_hex(out->properties.hz);
  log_text(" cpu=");log_hex(out->properties.cpu);log_text(" max_gap=");log_hex(out->max_gap);log_text("\n");
  return true;
 }
 if(native_tsc_admit(out))return true;
 log_text("HOST_CLOCK Hyper-V and CPUID.15H TSC admission rejected\n");
 return false;
}
