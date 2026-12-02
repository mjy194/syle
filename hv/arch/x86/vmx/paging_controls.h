#ifndef SYLE_VMX_PAGING_CONTROLS_H
#define SYLE_VMX_PAGING_CONTROLS_H
#include <stdbool.h>
#include <stdint.h>
static inline uint64_t vmx_paging_primary(uint64_t primary,uint64_t required,uint64_t native){
 return primary&~((~required)&native);
}
/* Caller proves the current VMCS/vCPU and legal native-operation policy.
 * Partial writes require entry quarantine and cleanup, not blind replay.
 * Unsupported PGE is a successful no-op; enabled describes committed state. */
static inline bool vmx_enable_paging(bool *enabled,uint64_t fixed0,uint64_t fixed1,
 uint64_t required,uint64_t native,void *ctx,
 bool (*read)(void*,uint32_t,uint64_t*),bool (*write)(void*,uint32_t,uint64_t)){
 if(*enabled||(fixed0&0x80)||!(fixed1&0x80))return true;
 uint64_t mask,primary;
 if(!read(ctx,0x6002,&mask)||mask!=UINT64_MAX||!read(ctx,0x4002,&primary))return false;
 if(!write(ctx,0x6002,mask&~UINT64_C(0x80))||
    !write(ctx,0x4002,vmx_paging_primary(primary,required,native)))return false;
 *enabled=true;return true;
}
#endif
