#include "../../hvpp/vm/firmware_dispatch.h"
#include "../../hvpp/vm/bsp_exits.h"
#include "../../hvpp/vm/exit_dispatch.h"
#include "../../hvpp/vm/vcpu/ext/pmu.h"
#include <assert.h>
#include <stdio.h>
#define SYLE_FIRMWARE_DISK
#define SYLE_FIRMWARE_HALT
#define SYLE_FIRMWARE_PAUSE
#define SYLE_RUNTIME_SMP
#define SYLE_GUEST_SMP
struct handle {uintptr_t owner;};
struct firmware_vm {
 struct {struct {uint64_t gpr[15],extra_cr4;bool pmu_available;} native; struct {uint64_t cr4;} mode; struct {bool ready;} irq_session;struct {bool active;} legacy_pic;struct {bool armed;} debug_pf;} bsp;
 struct {bool handoff;} smp;
 bool bsp_halted;
 struct handle vm_handle;
};
static struct firmware_vm firmware_vm;
static struct vm_exit_handlers installed;
static uint64_t rip=0x1000,length=1,flags=0x202,blocking,pending,vector,cs,dr7=0x400,event;
static unsigned failed_field,reads,writes,timers,halts,pauses,peers,fallbacks;
static bool write_ok=true,handler_ok=true;
static void log_text(const char *x){(void)x;}
static void log_hex(uint64_t x){(void)x;}
static bool rd(unsigned field,uint64_t *value){
 reads++;if(field==failed_field)return false;
 switch(field){
 case 0x681e:*value=rip;break;case 0x440c:*value=length;break;
 case 0x6400:*value=0;break;case 0x4408:*value=vector;break;
 case 0x0802:*value=cs;break;case 0x4816:*value=0xa09b;break;
 case 0x6820:*value=flags;break;case 0x4824:*value=blocking;break;
 case 0x6822:*value=pending;break;case 0x681a:*value=dr7;break;
 case 0x4016:*value=event;break;default:assert(0);
 }
 return true;
}
#define traced_rd rd
static bool wr(unsigned field,uint64_t value){writes++;assert(field==0x681e&&value==rip+length);return write_ok;}
static bool disk_cs_identity(uint64_t selector,uint64_t access){return selector==3&&access==0xa09b;}
static bool fboot_preemption_resume(uint64_t reason,uint64_t selector,uint64_t f,uint64_t b,uint64_t p,uint64_t d,uint64_t e,uint64_t v){
 timers++;assert(reason==52&&selector==cs&&f==flags&&p==pending&&d==dr7&&e==event&&v==0);
 return !b&&!p&&d==0x400&&!e&&handler_ok;
}
#ifdef SYLE_WINDOWS_GUEST
static bool win_irq_active(void){return true;}
static bool x86_flat_user32_cs(uint64_t c,uint64_t a){(void)c;(void)a;return false;}
#endif
static unsigned ap_route_selected;
static bool firmware_ap_timer_route(const char **step){(void)step;ap_route_selected=52;return true;}
static bool firmware_ap_halt_route(const char **step){(void)step;ap_route_selected=12;return true;}
static bool firmware_ap_pause_route(const char **step){(void)step;ap_route_selected=40;return true;}
static bool firmware_ap_io_route(const char **step){(void)step;ap_route_selected=30;return true;}
static bool firmware_ap_mmio_route(const char **step){(void)step;ap_route_selected=48;return true;}
static bool firmware_ap_cpuid_route(const char **step){(void)step;ap_route_selected=10;return true;}
static bool firmware_ap_cr_route(const char **step){(void)step;ap_route_selected=28;return true;}
static bool firmware_ap_msr_route(const char **step){(void)step;ap_route_selected=31;return true;}
static bool firmware_ap_exception_route(const char **step){(void)step;ap_route_selected=0;return true;}
static bool firmware_ap_dr_route(const char **step){(void)step;ap_route_selected=29;return true;}
static bool firmware_ap_invlpg_route(const char **step){(void)step;ap_route_selected=14;return true;}
static bool firmware_ap_rdtsc_route(const char **step){(void)step;ap_route_selected=16;return true;}
static bool firmware_ap_rdpmc_route(const char **step){(void)step;ap_route_selected=15;return true;}
static bool firmware_ap_xsetbv_route(const char **step){(void)step;ap_route_selected=55;return true;}
static bool firmware_ap_wbinvd_route(const char **step){(void)step;ap_route_selected=54;return true;}
static bool firmware_ap_vmx_route(const char **step){(void)step;ap_route_selected=23;return true;}
static enum vm_exit_action firmware_ap_dispatch_cb(void *ctx,const struct vm_exit_info *info,bool (*handler)(const char **)){
 assert(ctx==&firmware_vm&&info->cpu_id&&handler);
 const char *step="test";assert(handler(&step));
 unsigned expected=info->reason;
 if(expected==32)expected=31;
 if((expected>=19&&expected<=27)||expected==50||expected==53)expected=23;
 assert(ap_route_selected==expected);peers++;return VM_EXIT_CONTINUE;
}

#ifdef SYLE_DEBUG_L1_PF
static unsigned debug_exits;
static bool debug_pf_exit(unsigned id,void *cpu,uint64_t qualification){
 assert(!id&&cpu==&firmware_vm.bsp&&!qualification);debug_exits++;return true;
}
#endif
static bool firmware_wbinvd_exit(const struct firmware_exit_frame *f){assert(f);return handler_ok;}

static unsigned ios,mmios,cpuid_exits,commit_failures,cr_exits,msr_reads,msr_writes;
static bool firmware_rdmsr_exit(const struct firmware_exit_frame *f){assert(f);msr_reads++;return handler_ok;}
static bool firmware_wrmsr_exit(const struct firmware_exit_frame *f){assert(f);msr_writes++;return handler_ok;}
static bool firmware_cr_exit(const struct firmware_exit_frame *f){assert(f);cr_exits++;return handler_ok;}
/* This fixture checks routing; the migrated instructions are linked and tested separately. */
static bool firmware_bsp_route(const struct firmware_exit_frame *f){
 assert(f);
 if(f->reason==12){
  if(firmware_vm.smp.handoff&&firmware_vm.bsp.legacy_pic.active&&!(f->flags&0x200)){
   if(!wr(0x681e,f->rip+f->len))return false;
   firmware_vm.bsp_halted=true;return true;
  }
  ++halts;return handler_ok;
 }
 if(f->reason==40){++pauses;return handler_ok;}
 if(f->reason!=10)return handler_ok;
 if(!syle_bsp_instruction_state(f->reason,f)||f->len!=2)return false;
 ++cpuid_exits;
 if(!wr(0x681e,f->rip+f->len)){++commit_failures;return false;}
 firmware_vm.bsp.native.gpr[0]=1;firmware_vm.bsp.native.gpr[1]=7;firmware_vm.bsp.native.gpr[3]=4;
 return handler_ok;
}
static bool firmware_io_exit(const struct firmware_exit_frame *f){assert(f);ios++;return handler_ok;}
static bool firmware_mmio_exit(const struct firmware_exit_frame *f){assert(f);mmios++;return handler_ok;}
static enum vm_exit_action firmware_irq_window_cb(void *ctx,const struct vm_exit_info *info){assert(ctx==&firmware_vm&&info);return VM_EXIT_CONTINUE;}
static enum vm_exit_action firmware_external_irq_cb(void *ctx,const struct vm_exit_info *info){assert(ctx==&firmware_vm&&info);return VM_EXIT_CONTINUE;}
static enum vm_exit_action firmware_tpr_threshold_cb(void *ctx,const struct vm_exit_info *info){assert(ctx==&firmware_vm&&info);return VM_EXIT_CONTINUE;}
static enum vm_exit_action firmware_monitor_trap_cb(void *ctx,const struct vm_exit_info *info){assert(ctx==&firmware_vm&&info);return VM_EXIT_CONTINUE;}
static bool syle_vm_ctx_bind_exits(struct handle handle,const struct vm_exit_handlers *handlers);
#ifdef SYLE_DEBUG_L1_PF
static bool bsp_debug_pf_admit(uint64_t q){return debug_pf_exit(0,&firmware_vm.bsp,q);}
#endif
static bool firmware_exit_admit(uint64_t reason,struct firmware_exit_frame *out,bool *handled){
 const struct syle_exit_admission ops={
  .irq_ready=firmware_vm.bsp.irq_session.ready,.read=traced_rd,.raw_read=rd,.trace_text=log_text,.trace_hex=log_hex,
#ifdef SYLE_FIRMWARE_DISK
  .disk=true,.user_identity=disk_cs_identity,
#endif
#ifdef SYLE_WINDOWS_GUEST
  .windows=true,.user32=x86_flat_user32_cs,.win_irq=win_irq_active,
#endif
#ifdef SYLE_DEBUG_L1_PF
  .debug_pf=firmware_vm.bsp.debug_pf.armed?bsp_debug_pf_admit:NULL,
#endif
 };
 return syle_firmware_exit_admit(reason,out,handled,&ops);
}
static bool firmware_timer_exit(const struct firmware_exit_frame *f){
 return syle_firmware_timer(f,traced_rd,
#ifdef SYLE_FIRMWARE_DISK
 fboot_preemption_resume,
#else
 fpr_resume,
#endif
 log_text,log_hex);
}
static inline bool firmware_instruction_admit(uint64_t reason,const struct firmware_exit_frame *f){
 return syle_firmware_instruction_admit(reason,f,log_text);
}
#define SYLE_AP_ROUTE(name) firmware_ap_##name##_route
static enum vm_exit_action firmware_registered_exit(void *ctx,const struct vm_exit_info *info,
 uint32_t expected,bool (*handler)(const struct firmware_exit_frame*),bool (*ap_handler)(const char **)){
 return syle_firmware_registered(&firmware_vm,ctx,info,expected,handler,ap_handler,
#ifdef SYLE_GUEST_SMP
                                 firmware_ap_dispatch_cb,
#else
                                 NULL,
#endif
                                 firmware_exit_admit);
}
#define SYLE_FIRMWARE_ROUTE(slot, name, reason, bsp, ap) \
static enum vm_exit_action firmware_##name##_cb(void *ctx,const struct vm_exit_info *info){ \
 return firmware_registered_exit(ctx,info,reason,firmware_##bsp,SYLE_AP_ROUTE(ap)); \
}
#include "../../hvpp/vm/firmware_routes.def"
#undef SYLE_FIRMWARE_ROUTE
static enum vm_exit_action firmware_vmx_cb(void *ctx,const struct vm_exit_info *info){
 if(!info||!((info->reason>=19&&info->reason<=27)||info->reason==50||info->reason==53))return VM_EXIT_FAULT;
 return firmware_registered_exit(ctx,info,info->reason,firmware_bsp_route,SYLE_AP_ROUTE(vmx));
}
#undef SYLE_AP_ROUTE
static bool fmg_bind_dispatch(struct firmware_vm *vm){
 const struct vm_exit_handlers binding={
#define SYLE_FIRMWARE_ROUTE(slot, name, reason, bsp, ap) .on_##slot=firmware_##name##_cb,
#include "../../hvpp/vm/firmware_routes.def"
#undef SYLE_FIRMWARE_ROUTE
  .on_vmx_instruction=firmware_vmx_cb,
  .on_irq_window=firmware_irq_window_cb,.on_external_irq=firmware_external_irq_cb,
  .on_tpr_threshold=firmware_tpr_threshold_cb,.on_monitor_trap=firmware_monitor_trap_cb};
 struct vm_exit_handlers handlers;
 syle_firmware_exit_table(&handlers,vm,&binding);
 return vm->vm_handle.owner&&syle_vm_ctx_bind_exits(vm->vm_handle,&handlers);
}



static bool syle_vm_ctx_bind_exits(struct handle handle,const struct vm_exit_handlers *handlers){
 assert(handle.owner==17);installed=*handlers;return true;
}
static enum vm_exit_action dispatch(unsigned reason){
 struct vm_exit_info info={.reason=reason};return syle_vm_dispatch_exit(&installed,&info);
}
int main(void){
 firmware_vm.vm_handle.owner=17;
 assert(fmg_bind_dispatch(&firmware_vm));
 assert(!installed.on_fallback);
 assert(installed.on_preemption_timer&&installed.on_hlt&&installed.on_pause);
 assert(dispatch(52)==VM_EXIT_CONTINUE&&timers==1&&!writes&&!fallbacks);
 const unsigned fields[]={0x681e,0x440c,0x6400,0x4408,0x0802,0x6820,0x4824,0x6822,0x681a,0x4016};
 for(unsigned i=0;i<sizeof fields/sizeof fields[0];i++){
  failed_field=fields[i];unsigned before=timers;
  assert(dispatch(52)==VM_EXIT_FAULT&&timers==before&&!writes);
 }
 failed_field=0;vector=0x80000020;
 assert(dispatch(52)==VM_EXIT_FAULT&&!writes);
 vector=0x20;firmware_vm.bsp.irq_session.ready=true;
 assert(dispatch(52)==VM_EXIT_CONTINUE&&!writes);vector=0;
 blocking=8;
#ifdef SYLE_WINDOWS_GUEST
 assert(dispatch(52)==VM_EXIT_CONTINUE);
 blocking=3;assert(dispatch(52)==VM_EXIT_CONTINUE);
#else
 assert(dispatch(52)==VM_EXIT_FAULT);
#endif
 blocking=0;pending=1;assert(dispatch(52)==VM_EXIT_FAULT);pending=0;
 cs=3;assert(dispatch(52)==VM_EXIT_CONTINUE&&!writes);cs=0;
 assert(dispatch(12)==VM_EXIT_CONTINUE&&halts==1);
 assert(dispatch(40)==VM_EXIT_CONTINUE&&pauses==1);
 handler_ok=false;assert(dispatch(12)==VM_EXIT_FAULT&&dispatch(40)==VM_EXIT_FAULT);handler_ok=true;
 firmware_vm.smp.handoff=firmware_vm.bsp.legacy_pic.active=true;flags=2;
 assert(dispatch(12)==VM_EXIT_CONTINUE&&firmware_vm.bsp_halted&&writes==1&&halts==2);
 firmware_vm.bsp_halted=false;write_ok=false;
 assert(dispatch(12)==VM_EXIT_FAULT&&!firmware_vm.bsp_halted);
 struct vm_exit_info ap={.cpu_id=2,.reason=52};unsigned before=reads;
 assert(syle_vm_dispatch_exit(&installed,&ap)==VM_EXIT_CONTINUE&&peers==1&&reads==before);
 const unsigned ap_reasons[]={0,10,12,14,15,16,19,20,21,22,23,24,25,26,27,28,29,30,31,32,40,48,50,53,54,55};
 for(unsigned i=0;i<sizeof(ap_reasons)/sizeof(ap_reasons[0]);i++){
  ap.reason=ap_reasons[i];
  assert(syle_vm_dispatch_exit(&installed,&ap)==VM_EXIT_CONTINUE&&reads==before);
 }
 assert(!fallbacks);
 assert(dispatch(999)==VM_EXIT_UNHANDLED);
 const unsigned extra[]={0,14,15,16,19,20,21,22,23,24,25,26,27,29,50,53,54,55};
 flags=0x202;blocking=pending=vector=cs=0;
 for(unsigned i=0;i<sizeof extra/sizeof extra[0];i++)assert(dispatch(extra[i])==VM_EXIT_CONTINUE);

 flags=0x202;blocking=pending=0;vector=0;write_ok=true;
 struct firmware_exit_frame instruction={.flags=0x202};
 assert(firmware_instruction_admit(30,&instruction));
 instruction.flags|=UINT64_C(1)<<16;
 assert(!firmware_instruction_admit(30,&instruction)&&firmware_instruction_admit(48,&instruction));
 instruction.flags=0x302;
 assert(!firmware_instruction_admit(30,&instruction)&&!firmware_instruction_admit(48,&instruction));
 instruction.flags=0x202;instruction.blocking=1;
 assert(firmware_instruction_admit(16,&instruction)&&!firmware_instruction_admit(10,&instruction));
 instruction.blocking=0;instruction.pending_debug=1;
 assert(!firmware_instruction_admit(10,&instruction));
 assert(installed.on_io&&installed.on_mmio&&installed.on_cpuid&&installed.on_cr_access);
 assert(dispatch(28)==VM_EXIT_CONTINUE&&cr_exits==1);
 assert(installed.on_rdmsr&&installed.on_wrmsr);
 assert(dispatch(31)==VM_EXIT_CONTINUE&&msr_reads==1);
 assert(dispatch(32)==VM_EXIT_CONTINUE&&msr_writes==1);
 length=2;firmware_vm.bsp.native.gpr[0]=1;firmware_vm.bsp.native.gpr[2]=0;
 assert(dispatch(10)==VM_EXIT_CONTINUE&&cpuid_exits==1);
 assert(firmware_vm.bsp.native.gpr[0]==1&&firmware_vm.bsp.native.gpr[1]==7&&firmware_vm.bsp.native.gpr[3]==4);
 length=1;assert(dispatch(10)==VM_EXIT_FAULT&&cpuid_exits==1);
 length=2;flags=0x302;assert(dispatch(10)==VM_EXIT_FAULT&&cpuid_exits==1);flags=0x202;
 firmware_vm.bsp.native.gpr[2]=0;write_ok=false;
 assert(dispatch(10)==VM_EXIT_FAULT&&commit_failures==1);write_ok=true;length=1;
 assert(dispatch(30)==VM_EXIT_CONTINUE&&ios==1);
 assert(dispatch(48)==VM_EXIT_CONTINUE&&mmios==1);
 handler_ok=false;
 assert(dispatch(30)==VM_EXIT_FAULT&&dispatch(48)==VM_EXIT_FAULT&&!fallbacks);
 handler_ok=true;

#ifdef SYLE_DEBUG_L1_PF
 firmware_vm.bsp.debug_pf.armed=true;
 struct firmware_exit_frame frame;bool handled=false;
 assert(firmware_exit_admit(0,&frame,&handled)&&handled&&debug_exits==1);
#endif
 puts("registered exits: production admission, timer/HLT/PAUSE, device/CPUID routing, instruction gates and AP delegation PASS");
}
