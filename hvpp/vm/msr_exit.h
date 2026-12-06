#ifndef SYLE_VM_MSR_EXIT_H
#define SYLE_VM_MSR_EXIT_H
#include "firmware_dispatch.h"
#include "vcpu/instructions.h"
#include "../../hv/firmware_cpu_mode.h"
#ifdef __cplusplus
extern "C" {
#endif
struct ftsc_state;
struct fag_state;
struct syle_msr_ops {
 uint64_t *gpr;
 struct cpu_control_state *mode;
 struct fag_state *apic;
 bool *apic_failed;
 const struct ftsc_state *tsc;
 bool disk, gp_allowed, clear_nxe_check;
 bool (*inject_gp)(uint64_t);
 bool (*strict_gp)(uint64_t,unsigned);
 bool (*write)(uint32_t,uint64_t);
 bool (*commit_failed)(void);
 uint64_t (*next_ip)(uint64_t,uint64_t,uint64_t);
 bool (*efer_allowed)(uint64_t);
 bool (*mode_write)(const struct cpu_control_state *,enum fcm_register,uint64_t,struct cpu_control_state *);
 bool (*commit)(const struct cpu_control_state *);
 bool (*platform_id)(const struct cpu_instruction *,const struct firmware_exit_frame *);
 bool (*apic_base)(struct fag_state *,bool,uint64_t *);
 bool (*nested_support)(uint32_t);
 bool (*nested_read)(uint64_t *,uint64_t,unsigned);
 int (*profile_msr)(uint64_t,const struct firmware_exit_frame *);
 bool (*linux_support)(uint32_t);
 bool (*linux_msr)(uint64_t,unsigned,unsigned);
 bool (*tsc_exit)(uint64_t,const struct firmware_exit_frame *);
 void (*log)(const char *);
};
bool syle_msr_exit(uint64_t,const struct firmware_exit_frame *,const struct syle_msr_ops *);
#ifdef __cplusplus
}
#endif
#endif
