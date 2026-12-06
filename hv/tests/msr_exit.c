#include "../../hvpp/vm/msr_exit.h"
#include "../firmware_apic_guard.h"
#include "../firmware_tsc_read.h"
#include "../../hvpp/vm/vcpu/instructions.h"
#include "../firmware_cpu_mode.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#define SYLE_FIRMWARE_DISK
#include "../../hvpp/vm/bsp_exits.h"
struct fcp_result {uint32_t a,b,c,d;};

static struct {
 struct {
  struct {uint64_t gpr[15];} native;
  struct cpu_control_state mode;
  unsigned identity;
  struct {bool failed;struct fag_state device;} firmware_apic;
  struct {bool active;} legacy_pic;
  struct {bool active_attempt;} irq_session;
  struct {bool halted;} halt;
 } bsp;
 struct ftsc_state tsc;
 bool nested_enabled;
} firmware_vm;
static unsigned cpu,tsc_calls,linux_calls,nested_calls,gp_calls,commit_calls,failures,writes;
static uint32_t supported_linux,supported_nested;
static bool write_ok,commit_ok,model_ok;
static void log_text(const char *s){(void)s;}
static void log_hex(uint64_t v){(void)v;}
static bool clock_sync(void){return true;}
static bool tsc_source_ready(void){return true;}
static bool fcats_query(unsigned *c,bool ready,unsigned leaf,unsigned sub,struct fcp_result *out){
 assert(c==&cpu&&ready&&!sub);*out=(struct fcp_result){0};out->a=leaf;return true;
}
static bool traced_rd(unsigned field,uint64_t *out){assert(field==0x681a||field==0x4016);*out=field==0x681a?0x400:0;return true;}
static size_t io_instruction_fetch(uint64_t rip,uint8_t *b){(void)rip;b[0]=0x0f;return 1;}
static void io_instruction_diag(uint64_t rip){(void)rip;}
static bool pic_write(void *c,unsigned f,uint64_t v){(void)c;(void)f;(void)v;return true;}
static bool fpid_apply(unsigned *state,uint32_t sig,bool intel,uint64_t *g,uint64_t rip,unsigned len,unsigned cpl,uint32_t reason,
 const uint8_t *bytes,size_t n,bool admitted,void *ctx,bool (*write)(void *,unsigned,uint64_t)){
 (void)state;(void)sig;(void)intel;(void)g;(void)rip;(void)len;(void)cpl;(void)reason;(void)bytes;(void)n;(void)admitted;(void)ctx;(void)write;return true;
}
static bool wr(unsigned field,uint64_t value){assert(field==0x681e&&value==0x1002);writes++;return write_ok;}
static bool mode_commit_failed(void){failures++;return false;}
bool fag_base(struct fag_state *s,bool write,uint64_t *v){if(write)s->apic.irq.base=*v;else *v=s->apic.irq.base;return model_ok;}
static bool fcp_efer_allowed(uint64_t v){(void)v;return model_ok;}
static bool de_mode_write(const struct cpu_control_state *s,enum fcm_register r,uint64_t v,struct cpu_control_state *out){
 assert(r==FCM_EFER);*out=*s;out->efer=v;return model_ok;
}
static bool commit_mode(const struct cpu_control_state *s){commit_calls++;if(!commit_ok)return false;firmware_vm.bsp.mode=*s;return true;}
static bool firmware_inject_strict_gp(void *vm,uint64_t rip,unsigned len){assert(vm==&firmware_vm&&rip==0x1000&&len==2);gp_calls++;return true;}
static bool disk_linux_msr_supported(uint32_t id){return id==supported_linux;}
static bool disk_gs_msr(uint64_t rip,unsigned reason,unsigned len){assert(rip==0x1000&&(reason==31||reason==32)&&len==2);linux_calls++;return true;}
#ifdef SYLE_NESTED_VMX
static bool nested_msr_supported(uint32_t id){return id==supported_nested;}
static bool nested_read_msr(uint64_t *g,uint64_t rip,unsigned len){assert(g==firmware_vm.bsp.native.gpr&&rip==0x1000&&len==2);nested_calls++;return true;}
static bool firmware_inject_gp(void *bsp,uint64_t flags){assert(bsp==&firmware_vm.bsp&&flags==0x202);gp_calls++;return true;}
#endif
static bool firmware_tsc_exit(uint64_t reason,const struct firmware_exit_frame *f){assert((reason==31||reason==32)&&f->rip==0x1000);tsc_calls++;return true;}
static bool bsp_msr_platform_id(const struct cpu_instruction *insn,const struct firmware_exit_frame *f){
 const uint64_t rip=insn->rip,len=insn->length,reason=insn->reason,cs=f->cs;
  struct fcp_result vendor,signature;uint64_t dr7,event;
  if(!fcats_query(&cpu,tsc_source_ready(),0,0,&vendor)||!fcats_query(&cpu,tsc_source_ready(),1,0,&signature)||
   !traced_rd(0x681a,&dr7)||!traced_rd(0x4016,&event)||dr7!=0x400||event)return false;
  bool intel=vendor.b==0x756e6547&&vendor.d==0x49656e69&&vendor.c==0x6c65746e;
  uint8_t bytes[15];size_t available=io_instruction_fetch(rip,bytes);
  io_instruction_diag(rip);
  if(!clock_sync())return false;
  bool accepted=fpid_apply(&firmware_vm.bsp.identity,signature.a,intel,firmware_vm.bsp.native.gpr,rip,(unsigned)len,
   (unsigned)(cs&3),(uint32_t)reason,bytes,available,true,0,pic_write);
  log_text("OVMF.CLOCK_APIC virtual_platform_id signature=");log_hex(signature.a);
  log_text(" intel=");log_hex(intel);log_text(" accepted=");log_hex(accepted);log_text("\n");
  return accepted;
}
#ifdef SYLE_WINDOWS_GUEST
static int bsp_profile_msr(uint64_t reason,const struct firmware_exit_frame *f){
 const uint64_t rip=f->rip,len=f->len,q=f->q,flags=f->flags;
 if((reason==31||reason==32)&&len==2&&!q){
  uint32_t id=(uint32_t)firmware_vm.bsp.native.gpr[2];bool write=reason==32;
  uint64_t value=((uint64_t)(uint32_t)firmware_vm.bsp.native.gpr[3]<<32)|(uint32_t)firmware_vm.bsp.native.gpr[0];
  enum win_msr_result result;
  enum gpm_result pmu=gpm_guest_msr(&firmware_vm.bsp.native.pmu,firmware_vm.bsp.native.pmu_available,id,write,&value);
  if(pmu!=GPM_UNKNOWN)result=pmu==GPM_OK?WIN_MSR_VALID:WIN_MSR_INVALID;
  else if(id==0x277){
   if(write&&!win_types(value,true))return firmware_inject_gp(&firmware_vm.bsp,flags)?1:-1;
   if(write?!wr(0x2804,value):!rd(0x2804,&value))return -1;
   result=WIN_MSR_VALID;
  }else{
   bool enabled=(firmware_vm.memory->win_msrs.default_type&0x800)!=0;
   result=win_model_msr(&firmware_vm.memory->win_msrs,id,write,&value);
   if(result==WIN_MSR_VALID&&write&&id>=0x200&&id<=0x2ff&&
      (enabled||(firmware_vm.memory->win_msrs.default_type&0x800))&&
      (!fwm_update_types(firmware_vm.memory)||!FW_SHARED_INVEPT()
#ifdef SYLE_NESTED_VMX
       ||(firmware_vm.nested_enabled&&!nested_reset_ram_types())
#endif
      ))return -1;
  }
  if(result==WIN_MSR_INVALID)return firmware_inject_gp(&firmware_vm.bsp,flags)?1:-1;
  if(result==WIN_MSR_VALID){
   if(!wr(0x681e,rip+len))return -1;
   if(!write){firmware_vm.bsp.native.gpr[0]=(uint32_t)value;firmware_vm.bsp.native.gpr[3]=(uint32_t)(value>>32);}
   return 1;
  }
 }
 return 0;
}
#else
#ifdef SYLE_FIRMWARE_DISK
static bool bsp_strict_gp(uint64_t rip,unsigned len){return firmware_inject_strict_gp(&firmware_vm,rip,len);}
#endif
#endif
#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_NESTED_VMX)
static bool bsp_msr_gp(uint64_t flags){return firmware_inject_gp(&firmware_vm.bsp,flags);}
#endif
static bool firmware_msr_exit(uint64_t reason,const struct firmware_exit_frame *f){
 const struct syle_msr_ops ops={
  .gpr=firmware_vm.bsp.native.gpr,.mode=&firmware_vm.bsp.mode,.apic=&firmware_vm.bsp.firmware_apic.device,
  .apic_failed=&firmware_vm.bsp.firmware_apic.failed,.tsc=&firmware_vm.tsc,
  .write=wr,.commit_failed=mode_commit_failed,.efer_allowed=fcp_efer_allowed,.mode_write=de_mode_write,
  .commit=commit_mode,.platform_id=bsp_msr_platform_id,.apic_base=fag_base,.tsc_exit=firmware_tsc_exit,.log=log_text,
#ifdef SYLE_FIRMWARE_DISK
  .disk=true,.linux_support=disk_linux_msr_supported,.linux_msr=disk_gs_msr,
#ifdef SYLE_NESTED_VMX
  .nested_support=nested_msr_supported,.nested_read=firmware_vm.nested_enabled?nested_read_msr:NULL,
#endif
#ifdef SYLE_WINDOWS_GUEST
  .profile_msr=bsp_profile_msr,
#else
  .strict_gp=bsp_strict_gp,
#endif
#endif
#ifdef SYLE_WINDOWS_GUEST
  .gp_allowed=true,.inject_gp=bsp_msr_gp,.next_ip=x86_flat_user_next_ip,.clear_nxe_check=(cpu.extended_edx&(1u<<20))!=0,
#elif defined(SYLE_NESTED_VMX)
  .gp_allowed=firmware_vm.nested_enabled&&firmware_vm.bsp.legacy_pic.active&&
              !firmware_vm.bsp.irq_session.active_attempt&&!firmware_vm.bsp.halt.halted,
  .inject_gp=bsp_msr_gp,
#endif
 };
 return syle_msr_exit(reason,f,&ops);
}
static bool firmware_rdmsr_exit(const struct firmware_exit_frame *f){return firmware_msr_exit(31,f);}
static bool firmware_wrmsr_exit(const struct firmware_exit_frame *f){return firmware_msr_exit(32,f);}

static struct firmware_exit_frame reset(uint32_t id){
 memset(&firmware_vm,0,sizeof firmware_vm);firmware_vm.bsp.native.gpr[2]=id;
 firmware_vm.bsp.mode.efer=0x100000002;firmware_vm.bsp.firmware_apic.device.apic.irq.base=0xfee00000;
 tsc_calls=linux_calls=nested_calls=gp_calls=commit_calls=failures=writes=0;
 supported_linux=supported_nested=UINT32_MAX;write_ok=commit_ok=model_ok=true;
 return (struct firmware_exit_frame){.rip=0x1000,.len=2,.flags=0x202};
}
int main(void){
 struct firmware_exit_frame f=reset(0xc0000080);
 assert(firmware_rdmsr_exit(&f)&&firmware_vm.bsp.native.gpr[0]==2&&firmware_vm.bsp.native.gpr[3]==1&&writes==1);
 f=reset(0xc0000080);firmware_vm.bsp.native.gpr[0]=5;firmware_vm.bsp.native.gpr[3]=2;
 assert(firmware_wrmsr_exit(&f)&&firmware_vm.bsp.mode.efer==0x200000005&&commit_calls==1&&writes==1);
 f=reset(0xc0000080);commit_ok=false;assert(!firmware_wrmsr_exit(&f)&&!writes);
 f=reset(0xc0000080);write_ok=false;assert(!firmware_wrmsr_exit(&f)&&commit_calls==1&&failures==1);
 f=reset(0x1b);firmware_vm.bsp.native.gpr[0]=0xfee00800;write_ok=false;
 assert(!firmware_wrmsr_exit(&f)&&firmware_vm.bsp.firmware_apic.failed&&firmware_vm.bsp.firmware_apic.device.apic.irq.base==0xfee00000);
 f=reset(0x1b);assert(firmware_rdmsr_exit(&f)&&firmware_vm.bsp.native.gpr[0]==0xfee00000&&writes==1);
 f=reset(0xce);assert(firmware_rdmsr_exit(&f)&&gp_calls==1&&!writes);
 f=reset(0x10);assert(firmware_rdmsr_exit(&f)&&tsc_calls==1&&!writes);
 f=reset(0x10);supported_linux=0x10;assert(firmware_rdmsr_exit(&f)&&linux_calls==1&&!tsc_calls);
 f=reset(0x10);f.flags|=0x100;assert(!firmware_rdmsr_exit(&f)&&!tsc_calls&&!writes);
 f=reset(0x999);assert(!firmware_rdmsr_exit(&f)&&!writes);
#ifdef SYLE_NESTED_VMX
 f=reset(0x10);firmware_vm.nested_enabled=true;supported_nested=supported_linux=0x10;
 assert(firmware_rdmsr_exit(&f)&&nested_calls==1&&!linux_calls&&!tsc_calls);
 f=reset(0x999);firmware_vm.nested_enabled=firmware_vm.bsp.legacy_pic.active=true;
 assert(firmware_rdmsr_exit(&f)&&gp_calls==1&&!writes);
#endif
 puts("MSR exit: actual routing priority, EFER/APIC commit, TSC delegation and rejection PASS");
}
