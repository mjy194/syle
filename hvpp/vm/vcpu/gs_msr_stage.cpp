#include "gs_msr_stage.h"
#include "msr_instruction.hpp"
using syle::msr_instruction;
static constexpr bool canonical(uint64_t x){return msr_instruction::canonical(x);}
bool lvm_gs_emulate(const struct lvm_gs_state *s,uint64_t reason,unsigned len,
 struct lvm_gs_change *out){
 if(!s||!out)return false;
 const msr_instruction instruction(s->rax,s->rcx,s->rdx,s->rip,s->cpl,reason,len);
 if(!instruction.valid()||instruction.index()!=UINT32_C(0xc0000101)||
    !canonical(s->gs_base))return false;
 lvm_gs_change c{};
 c.next=*s;
 if(instruction.writes()){
  uint64_t v=instruction.value();
  if(!canonical(v))return false;
  c.next.gs_base=v;c.write_vmcs=true;c.field=0x6810;c.value=v;
 }else{
  c.next.rax=(uint32_t)s->gs_base;c.next.rdx=(uint32_t)(s->gs_base>>32);
 }
 c.next.rip=instruction.next_rip();*out=c;return true;
}
