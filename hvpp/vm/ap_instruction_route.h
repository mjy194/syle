#ifndef SYLE_VM_AP_INSTRUCTION_ROUTE_H
#define SYLE_VM_AP_INSTRUCTION_ROUTE_H
#include "vcpu/instructions.h"
#ifdef __cplusplus
extern "C" {
#endif
struct syle_ap_instruction_route {
    uint64_t *gpr;
    uint32_t *xcr0;
    uint64_t reason,rip,qualification,cr4;
    bool handoff,ia32e,scaled_tsc,nested_enabled;
    const struct cpu_instruction_io *io;
    struct cpu_instruction (*instruction)(uint64_t);
    bool (*read)(uint32_t,uint64_t *);
    bool (*write)(uint32_t,uint64_t);
    bool (*timer)(void);
    bool (*mmio)(void);
    bool (*debug_pf)(void);
    bool (*cr)(uint64_t,uint64_t);
    bool (*cache)(uint64_t,uint64_t);
    bool (*dr)(uint64_t,uint64_t);
    bool (*halt)(uint64_t);
    bool (*pause)(uint64_t);
    bool (*pio)(const struct cpu_instruction *);
    bool (*cpuid)(void *,uint32_t,uint32_t,struct cpu_cpuid_result *);
    bool (*tsc_handles)(uint64_t,uint32_t);
    bool (*tsc)(const struct cpu_instruction *);
    bool (*msr)(const struct cpu_instruction *);
    bool (*nested_msr)(uint32_t);
    bool (*nested)(const struct cpu_instruction *);
    bool (*invlpg)(const uint64_t *,uint64_t,uint64_t,unsigned,bool);
    bool (*rdpmc)(uint64_t);
    bool (*xcr0_write)(uint32_t *,uint32_t,uint64_t);
    bool (*gp)(void);
};
bool syle_route_ap_instruction(const struct syle_ap_instruction_route *,const char **);
#ifdef __cplusplus
}
#endif
#endif
