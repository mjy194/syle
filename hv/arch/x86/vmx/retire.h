#ifndef SYLE_VMX_RETIRE_H
#define SYLE_VMX_RETIRE_H
#include <stdbool.h>
#include <stdint.h>
struct vmx_retirement {uint64_t flags,blocking;};
/* Restricted admission for callers that do not implement guest debug delivery:
 * TF clear, no pending debug, DR7 reset value, no entry event or valid IDT
 * vectoring. Permit NMI blocking and one valid STI/MOV-SS shadow. This is not
 * a universal instruction-retirement policy. The caller freezes execution and
 * owns the selected VMCS; opcode, privilege and next-IP are checked separately.
 * Failed reads or admission leave the output untouched. */
static inline bool vmx_quiet_retirement_valid(uint64_t flags,uint64_t blocking){
 return (flags&2)&&!(flags&0x100)&&!(blocking&~UINT64_C(0xb))&&
        (blocking&3)!=3&&(!(blocking&1)||(flags&0x200));
}
static inline bool vmx_capture_quiet_retirement(struct vmx_retirement*out,void*ctx,
 bool(*read)(void*,uint32_t,uint64_t*)){
 if(!out||!read)return false;
 const uint32_t fields[]={0x6820,0x4824,0x6822,0x681a,0x4016,0x4408};
 uint64_t v[6];
 for(unsigned i=0;i<6;i++)if(!read(ctx,fields[i],&v[i]))return false;
 if(!vmx_quiet_retirement_valid(v[0],v[1])||v[2]||v[3]!=0x400||v[4]||
    v[5]>UINT32_MAX||(v[5]&UINT64_C(0x80000000)))return false;
 *out=(struct vmx_retirement){v[0],v[1]};return true;
}
/* Commit an already validated instruction on its selected VMCS: RF first,
 * STI/MOV-SS shadow next, RIP last. Preserve unrelated blocking (e.g. NMI).
 * Caller proves next-IP/mode/debug/event admission and holds a stable busy
 * guard. This helper owns no guard: caller must poison it on any failure.
 * Recheck the caller's guard after every callback before another write. */
static inline bool vmx_retire(uint64_t flags,uint64_t blocking,uint64_t next,
 const bool *failed,const bool *busy,void *ctx,bool(*write)(void*,uint32_t,uint64_t)){
 if(!failed||!busy||*failed||!*busy||!write)return false;
 if((flags&0x10000)&&(!write(ctx,0x6820,flags&~UINT64_C(0x10000))||*failed||!*busy))return false;
 if((blocking&3)&&(!write(ctx,0x4824,blocking&~UINT64_C(3))||*failed||!*busy))return false;
 return write(ctx,0x681e,next)&&!*failed&&*busy;
}
#endif
