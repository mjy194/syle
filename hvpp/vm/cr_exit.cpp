#include "cr_exit.h"
static bool admit(const struct firmware_exit_frame *f,const struct syle_cr_ops *ops){
 if(!syle_bsp_instruction_state(28,f)){
  ops->trace_text("OVMF.CLOCK_APIC reject=instruction_state\n");return false;
 }
 return true;
}
bool syle_cr_exit(struct cpu_control_state *mode,const struct firmware_exit_frame *f,const struct syle_cr_ops *ops){
 const uint64_t rip=f->rip,len=f->len,q=f->q;
 if((q&15)==8){
  if(len>15)return false;
  return ops->cr8(rip,q,(unsigned)len,f->flags,f->blocking,f->pending_debug,(uint32_t)f->vector);
 }
 if(!admit(f,ops)||len<1||len>15||rip>UINT64_MAX-len)return false;
  if(mode->ia32e&&!ops->encoding(rip,q,(unsigned)len))return false;
  unsigned cr=q&15,access=(q>>4)&3,reg=(q>>8)&15;
  if((q&~UINT64_C(0xf3f))||(cr!=0&&cr!=3&&cr!=4)||access>1)return false;
  if(access==0){uint64_t v;struct cpu_control_state n;if(!ops->reg_read(reg,&v))return false;
   bool de_transition=cr==4&&((mode->cr4^v)&8);
   if(de_transition){
    uint8_t bytes[15];size_t count=ops->fetch(rip,bytes);uint64_t hw0,hw4,shadow0,shadow4,mask0,mask4;
    uint64_t expected_mask=UINT64_MAX;
    if(ops->windows&&ops->native_paging)expected_mask&=~UINT64_C(0x80);
    ops->diag(rip);
    if(!ops->irq_ready||!ops->identity()||!ops->boot_encoding(q,(unsigned)len,bytes,count)||!ops->read(0x6800,&hw0)||!ops->read(0x6804,&hw4)||
     !ops->read(0x6004,&shadow0)||!ops->read(0x6006,&shadow4)||!ops->read(0x6000,&mask0)||!ops->read(0x6002,&mask4)||
     mask0!=UINT64_MAX||mask4!=expected_mask||shadow0!=mode->cr0||((shadow4&mask4)|(hw4&~mask4))!=mode->cr4||
     hw0!=(mode->cr0|(ops->cr0_fixed0&~UINT64_C(0x80000001)))||hw4!=(mode->cr4|0x2000))return false;
    ops->trace_text("OVMF.IRQ DE_config actual_hw4=");ops->trace_hex(hw4);ops->trace_text(" shadow4=");ops->trace_hex(shadow4);
    ops->trace_text(" host_edx=");ops->trace_hex(ops->host_edx);ops->trace_text(" fixed1=");ops->trace_hex(ops->cr4_fixed1);ops->trace_text(" all_MOVDR_failstop\n");
   }
   if(!ops->mode_write(mode,cr==0?FCM_CR0:(cr==3?FCM_CR3:FCM_CR4),v,&n))return false;
   /* A CR3 reload changes only the page-table root. VPID is disabled, so
    * VM entry invalidates the guest translations even for a same-root reload. */
   if(ops->windows&&cr==3){
    if(!ops->write(0x6802,n.cr3))return ops->commit_failed();
    mode->cr3=n.cr3;
   }else
   if(!ops->commit(&n))return false;
   if(de_transition){uint64_t hw,shadow;if(!ops->read(0x6804,&hw)||!ops->read(0x6006,&shadow)||hw!=(v|0x2000)||shadow!=v)return ops->commit_failed();
    ops->trace_text("OVMF.IRQ DE_config readback_hw4=");ops->trace_hex(hw);ops->trace_text(" shadow4=");ops->trace_hex(shadow);ops->trace_text(" ISR=");ops->trace_hex(ops->irq_in_service);ops->trace_text(" pending=");ops->trace_hex(ops->irq_pending);ops->trace_text(" configuration_only\n");}
  }
  else if(!ops->reg_write(reg,cr==0?mode->cr0:(cr==3?mode->cr3:mode->cr4)))return false;


 uint64_t next=rip+len;
 if(ops->windows)next=ops->next_ip(f->cs,f->user_ar,next);
 if(!ops->write(0x681e,next))return ops->commit_failed();
 return true;
}
