#ifndef SYLE_VMX_TPR_SHADOW_H
#define SYLE_VMX_TPR_SHADOW_H
#include "../../../../hvpp/hv/vmx/tpr_shadow.h"
struct vmx_tpr_ops {
 void *ctx;
 uint64_t (*allocate)(void*);
 uint8_t *(*map)(void*,uint64_t);
 bool (*read)(void*,uint32_t,uint64_t*);
 bool (*write)(void*,uint32_t,uint64_t);
};
static inline uint64_t vmx_tpr_controls(uint64_t primary){
 return (primary&~(UINT64_C(3)<<19))|(UINT64_C(1)<<21);
}
/* Caller owns the stopped vCPU and current VMCS. No callback may reenter.
 * Unsupported capability is a no-op. Programming may partially succeed:
 * retain the page, stop entry and detach VMCS before releasing after failure.
 * Rebinding an existing page is allowed only at the caller's reset boundary. */
static inline bool vmx_tpr_bind(struct vcpu_tpr_shadow *tpr,uint64_t capabilities,
 uint8_t priority,const struct vmx_tpr_ops *ops){
 if((capabilities&(3u<<19))||!(capabilities&(UINT64_C(1)<<53)))return true;
 uint64_t primary;
 if(!ops->read(ops->ctx,0x4002,&primary))return false;
 if(!tpr->page)tpr->page=ops->allocate(ops->ctx);
 if(!tpr->page)return false;
 uint8_t *page=ops->map(ops->ctx,tpr->page);
 if(!page)return false;
 for(unsigned i=0;i<4096;i++)page[i]=0;
 page[0x80]=priority;
 if(!ops->write(ops->ctx,0x2012,tpr->page)||!ops->write(ops->ctx,0x401c,0)||
    !ops->write(ops->ctx,0x4002,vmx_tpr_controls(primary)))return false;
 tpr->value=page+0x80;tpr->threshold=0;
 return true;
}
#endif
