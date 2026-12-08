#ifndef SYLE_FIRMWARE_TSC_READ_H
#define SYLE_FIRMWARE_TSC_READ_H
#include "firmware_irq_apic.h"
#ifdef __cplusplus
extern "C" {
#endif
/* The counter advances at the admitted reference frequency from its boot
 * origin. Each read uses the latest sample from the same domain and CPU.
 * Profiles with adjustment enabled virtualize both IA32_TSC and
 * IA32_TSC_ADJUST. Writes retire before the new offset becomes visible.
 * All MSR accesses require CPL0 and never access a host MSR. */
struct ftsc_state {
 uint64_t domain,epoch,origin,last,max_gap,adjustment;
 uint32_t cpu;
 bool ready,busy,failed,adjustable;
};
static inline bool ftsc_handles(const struct ftsc_state *s,unsigned reason,uint32_t msr){
 if(reason==16)return true;
 if(reason==31&&msr==0x10)return true;
 return s->adjustable&&(reason==31||reason==32)&&(msr==0x10||msr==0x3b);
}
struct ftsc_sample {uint64_t domain,epoch,reference;uint32_t cpu;bool source_admitted;};
bool ftsc_init(struct ftsc_state*,uint64_t domain,uint64_t epoch,uint64_t boot_reference,uint64_t max_gap,uint32_t cpu);
bool ftsc_sample(struct ftsc_state*,uint64_t domain,uint64_t epoch,uint32_t cpu,uint64_t reference);
enum fat_result ftsc_read(struct ftsc_state*,const struct ftsc_sample*,uint64_t[15],
 const struct fmm_memory*,const struct fat_exit*,unsigned length,bool exclusive,
 void*,lei_write);
#ifdef __cplusplus
}
#endif
#endif
