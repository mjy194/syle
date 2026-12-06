#include "msr_exit.h"
extern "C" {
#include "../../hv/firmware_apic_guard.h"
#include "../../hv/firmware_tsc_read.h"
}
namespace {
struct access { const firmware_exit_frame *f; const syle_msr_ops *o; };
bool write_field(void *raw,uint32_t field,uint64_t value){
 const auto &a=*static_cast<access *>(raw);
 if(field==0x681e&&a.o->next_ip)value=a.o->next_ip(a.f->cs,a.f->user_ar,value);
 return a.o->write(field,value)||a.o->commit_failed();
}
bool inject_gp(void *raw){
 const auto &a=*static_cast<access *>(raw);
 return a.o->gp_allowed&&a.f->len==2&&a.o->inject_gp(a.f->flags);
}
bool write_efer(void *raw,uint64_t value){
 const auto &a=*static_cast<access *>(raw);
 cpu_control_state next;
 const auto check=a.o->clear_nxe_check?value&~UINT64_C(0x800):value;
 return a.o->efer_allowed(check)&&a.o->mode_write(a.o->mode,FCM_EFER,value,&next)&&a.o->commit(&next);
}
bool supports(void *,uint32_t msr){return msr==0x17||msr==0x1b;}
bool special(void *raw,const cpu_instruction *i){
 const auto &a=*static_cast<access *>(raw);const auto &o=*a.o;
 switch(static_cast<uint32_t>(i->gpr[2])){
 case 0x17:return o.platform_id(i,a.f);
 case 0x1b:{
  if(i->length!=2||*o.apic_failed)return false;
  uint64_t value=static_cast<uint32_t>(o.gpr[0])|(uint64_t(static_cast<uint32_t>(o.gpr[3]))<<32);
  auto staged=*o.apic;
  if(!o.apic_base(&staged,i->reason==32,&value))return false;
  if(!o.write(0x681e,i->rip+i->length)){*o.apic_failed=true;return false;}
  *o.apic=staged;
  if(i->reason==31){o.gpr[0]=static_cast<uint32_t>(value);o.gpr[3]=static_cast<uint32_t>(value>>32);}
  return true;
 }
 default:return false;
 }
}
}
bool syle_msr_exit(uint64_t reason,const firmware_exit_frame *f,const syle_msr_ops *o){
 if(!syle_firmware_instruction_admit(reason,f,o->log))return false;
 const uint64_t rip=f->rip,len=f->len;
 const auto id=static_cast<uint32_t>(o->gpr[2]);
 if(o->disk){
  if(o->nested_read&&reason==31&&o->nested_support(o->gpr[2]))return o->nested_read(o->gpr,rip,len);
  if(o->profile_msr){
   const auto handled=o->profile_msr(reason,f);
   if(handled)return handled>0;
  }
  if(reason==31&&id==0xce)return o->strict_gp?o->strict_gp(rip,len):len==2&&o->inject_gp(f->flags);
  if((reason==31||reason==32)&&o->linux_support(id))return o->linux_msr(rip,reason,len);
 }
 if(ftsc_handles(o->tsc,reason,id))return o->tsc_exit(reason,f);
 if(len<1||len>15||rip>UINT64_MAX-len)return false;
 access ctx{f,o};
 const cpu_instruction i{o->gpr,rip,len,f->q,reason,o->mode->cr4};
 const cpu_instruction_io io{&ctx,nullptr,write_field,inject_gp};
 cpu_msr_binding binding{};
 binding.extended=true;binding.efer=o->mode->efer;
 binding.extended_supported=supports;binding.extended_access=special;binding.write_efer=write_efer;
 return cpu_instruction_msr(&i,&io,&binding);
}
