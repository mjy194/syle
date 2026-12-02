#ifndef SYLE_VCPU_PIT2_IO_H
#define SYLE_VCPU_PIT2_IO_H
#include "../devices/pit/channel2.h"
enum lpit_result {LPIT_REJECTED=-1,LPIT_FATAL=-2,LPIT_COMMITTED=0};
enum lpit_result lpit2_io(struct lpit2*,uint64_t[15],uint64_t rip,unsigned cpl,uint32_t reason,uint64_t qualification,unsigned length,uint64_t tick,void*,bool(*)(void*,uint32_t,uint64_t));
/* RDTSC reason16: TSC=tick*1000, virtual1193182000Hz, not host frequency.
 * CPL0/CPL3 supported; caller must reject CPL3 with CR4.TSD set.
 * Both paths require the SAME logical clock; multiplication overflow rejects. */
enum lpit_result lpit2_rdtsc(struct lpit2*,uint64_t[15],uint64_t rip,unsigned cpl,uint32_t reason,unsigned length,uint64_t tick,void*,bool(*)(void*,uint32_t,uint64_t));
#endif
