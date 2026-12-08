#ifndef SYLE_FIRMWARE_BOOT_CPU_H
#define SYLE_FIRMWARE_BOOT_CPU_H
#include "firmware_active_cpu_tsc.h"
#include <stddef.h>
#include "firmware_cpu_mode.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Capture once on the boot processor so every guest CPU reports the same model.
 * Feature bits, topology and model-specific registers use the virtual profile. */
struct win_cpu_identity {
 uint32_t signature;
 struct fcp_result brand[3];
};
static inline void win_report_cpu_identity(const struct win_cpu_identity *identity,
                                           uint32_t leaf,struct fcp_result *r){
 if(leaf==1)r->a=identity->signature;
 if(leaf>=0x80000002u&&leaf<=0x80000004u) *r=identity->brand[leaf-0x80000002u];
}
static inline void win_xstate_cpuid(uint32_t leaf,uint32_t sub,uint32_t caps,uint64_t cr4,struct fcp_result *r){
 if(leaf==7&&!sub&&(caps&FCM_FSGSBASE))r->b|=1;
 if(!(caps&FCM_OSXSAVE))return;
 if(leaf==1){
  r->c|=1u<<26;
  if(cr4&FCM_OSXSAVE)r->c|=1u<<27;
 }
 if(leaf==13&&!sub)*r=(struct fcp_result){3,576,576,0};
}
#ifdef SYLE_WINDOWS_RAM_4G
#define FBOOT_PHYSICAL_BITS 36u
#else
#define FBOOT_PHYSICAL_BITS 32u
#endif
/* One fixed reset-through-Linux CPU contract; host capability checked. */
bool fboot_query(const struct fcp_host*,bool,uint32_t,uint32_t,struct fcp_result*);
bool fboot_efer_allowed(uint64_t);
bool fboot_cr_encoding(uint64_t,unsigned,const uint8_t*,size_t);
bool fboot_preemption_resume(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
#ifdef __cplusplus
}
#endif
#endif
