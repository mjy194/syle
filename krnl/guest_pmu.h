#ifndef SYLE_GUEST_PMU_H
#define SYLE_GUEST_PMU_H
#include <stdbool.h>
#include <stdint.h>

/* Two 40-bit programmable PMCs. Architectural events 0 and 1 are core
 * cycles and instructions retired. All other architectural events are masked. */
#define GPM_COUNTERS 2u
#define GPM_MASK ((UINT64_C(1)<<40)-1)
#define GPM_GLOBAL_MASK ((1u<<GPM_COUNTERS)-1)
#define GPM_CPUID_EAX (2u|(GPM_COUNTERS<<8)|(40u<<16)|(7u<<24))
#define GPM_CPUID_EBX 0x7cu

struct guest_pmu {
    uint64_t counter[GPM_COUNTERS];
    uint32_t select[GPM_COUNTERS], global, status;
    bool pmi;
};

static inline bool gpm_rdpmc(const struct guest_pmu *p,bool available,uint32_t index,
                             unsigned cpl,uint64_t cr4,uint64_t *value) {
    if(!available||index>=GPM_COUNTERS||(cpl&&!(cr4&(1u<<8))))return false;
    *value=p->counter[index];
    return true;
}

enum gpm_result { GPM_UNKNOWN, GPM_OK, GPM_GP };
static inline void gpm_reset(struct guest_pmu *p) {
    *p=(struct guest_pmu){.global=GPM_GLOBAL_MASK};
}
static inline bool gpm_valid_global(uint64_t value) {
    return !(value & ~(uint64_t)GPM_GLOBAL_MASK);
}
static inline enum gpm_result gpm_msr(struct guest_pmu *p,uint32_t msr,bool write,uint64_t *v) {
    if(msr>=0xc1 && msr<0xc1+GPM_COUNTERS) {
        unsigned i=msr-0xc1;
        if(write) p->counter[i]=(uint64_t)(int64_t)(int32_t)*v & GPM_MASK;
        else *v=p->counter[i];
    } else if(msr>=0x186 && msr<0x186+GPM_COUNTERS) {
        unsigned i=msr-0x186;
        if(write) {
            /* No pin control or cross-thread counting. */
            if(*v & ~UINT64_C(0xffd7ffff)) return GPM_GP;
            p->select[i]=(uint32_t)*v;
        } else *v=p->select[i];
    } else if(msr==0x38f) {
        if(write) {
            if(!gpm_valid_global(*v)) return GPM_GP;
            p->global=(uint32_t)*v;
        } else *v=p->global;
    } else if(msr==0x38e) {
        if(write) return GPM_GP;
        *v=p->status;
    } else if(msr==0x390) {
        if(write) {
            if(!gpm_valid_global(*v)) return GPM_GP;
            p->status &= ~(uint32_t)*v;
        } else *v=0;
    } else return GPM_UNKNOWN;
    return GPM_OK;
}
/* The Windows compatibility profile retains GLOBAL_CTRL as per-vCPU
 * software state even when this domain has no hardware counting backend. */
static inline enum gpm_result gpm_guest_msr(struct guest_pmu *p,bool counting,
                                            uint32_t msr,bool write,uint64_t *value) {
    if(!counting && msr!=0x38f)return GPM_UNKNOWN;
    return gpm_msr(p,msr,write,value);
}

/* Only allow known architectural event encodings on the physical PMC.
 * INT is handled against the virtual counter width, never on the host. */
static inline uint32_t gpm_event(const struct guest_pmu *p,unsigned i) {
    uint32_t sel=p->select[i],event=sel&0xffff;
    if(!(p->global&(1u<<i)) || !(sel&(1u<<22)) || !(sel&(3u<<16)))return 0;
    if(event!=0x003c && event!=0x00c0)return 0;
    return sel&~(1u<<20);
}
static inline void gpm_account(struct guest_pmu *p,unsigned i,uint64_t delta) {
    if(delta>GPM_MASK-p->counter[i]){
        p->status|=1u<<i;
        if(p->select[i]&(1u<<20))p->pmi=true;
    }
    p->counter[i]=(p->counter[i]+delta)&GPM_MASK;
}
#endif
