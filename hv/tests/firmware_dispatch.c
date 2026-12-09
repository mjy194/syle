#include "../../hvpp/vm/firmware_dispatch.h"

#include <assert.h>
#include <stdio.h>
#include "hvpp/vm/exit_dispatch.h"
#include "hvpp/hv/abi/cpu_exit.h"
#define SYLE_GUEST_SMP 1
#define FW_CPU_COUNT 3
struct ap { uint64_t entries; uint64_t last_reason; struct { struct { uint32_t resume; } native; struct vm_exit_info exit; } execution; };
struct firmware_vm { struct {struct vm_exit_info exit;} bsp; struct ap aps[2]; unsigned selected_ap; uintptr_t vm_handle; } firmware_vm;
#define firmware_ap firmware_vm.aps[firmware_vm.selected_ap-1]
static unsigned ap_calls,bsp_calls,failures,timers;
static struct {struct {struct {struct {unsigned timer_shift;} caps;} host;} bsp;} host_pool;
static bool wr(unsigned field,uint64_t value){assert(field==0x482e&&value==(UINT64_C(1)<<(28-host_pool.bsp.host.caps.timer_shift)));timers++;return true;}
static bool reject_router,fail_handler;
static bool firmware_ap_cpuid_route(const char **step) { ++ap_calls; *step="injected"; return !fail_handler; }
static bool firmware_ap_failure(const char *step,bool entered) { assert(step&&entered); ++failures; return false; }

static bool firmware_exit_admit(uint64_t reason,struct firmware_exit_frame *out,bool *handled){out->reason=reason;*handled=false;return true;}
static bool firmware_bsp_route(const struct firmware_exit_frame *f){assert(f->reason==10);++bsp_calls;return true;}
static bool firmware_timer_exit(const struct firmware_exit_frame *f){assert(f->reason==52);return true;}
static enum vm_exit_action syle_vm_ctx_dispatch_exit(uintptr_t,const struct vm_exit_info *);
static bool firmware_ap_timer_route(const char **step){(void)step;return syle_firmware_ap_timer(host_pool.bsp.host.caps.timer_shift,wr);}
static enum vm_exit_action firmware_ap_dispatch_cb(void *ctx,const struct vm_exit_info *info,syle_ap_exit_fn handler){
 return syle_firmware_ap_registered(&firmware_vm,ctx,info,FW_CPU_COUNT,firmware_vm.selected_ap,firmware_ap.last_reason,handler,firmware_ap_failure);
}
static bool firmware_ap_dispatch_entry(void){
 syle_firmware_ap_begin(&firmware_ap.entries,&firmware_ap.execution.native.resume);
 struct vm_exit_info info=firmware_ap.execution.exit;
 if(!syle_firmware_dispatch_receipt(&info,firmware_vm.selected_ap,firmware_ap.last_reason))
  return firmware_ap_failure("dispatch.snapshot",true);
 return syle_vm_ctx_dispatch_exit(firmware_vm.vm_handle,&info)==VM_EXIT_CONTINUE||firmware_ap_failure("dispatch.vm_router",true);
}
static enum vm_exit_action firmware_cpuid_cb(void *ctx,const struct vm_exit_info *info){
 return syle_firmware_registered(&firmware_vm,ctx,info,10,firmware_bsp_route,firmware_ap_cpuid_route,firmware_ap_dispatch_cb,firmware_exit_admit);
}
static enum vm_exit_action firmware_timer_cb(void *ctx,const struct vm_exit_info *info){
 return syle_firmware_registered(&firmware_vm,ctx,info,52,firmware_timer_exit,firmware_ap_timer_route,firmware_ap_dispatch_cb,firmware_exit_admit);
}
static bool dispatch(uint64_t reason){
 struct vm_exit_info info=firmware_vm.bsp.exit;
 return syle_firmware_dispatch_receipt(&info,0,reason)&&syle_vm_ctx_dispatch_exit(firmware_vm.vm_handle,&info)==VM_EXIT_CONTINUE;
}

static enum vm_exit_action syle_vm_ctx_dispatch_exit(uintptr_t handle,const struct vm_exit_info *info) {
 assert(handle==17 && info->owner_cpu==0);
 if(reject_router)return VM_EXIT_FAULT;
 const struct vm_exit_handlers handlers={.ctx=&firmware_vm,.on_cpuid=firmware_cpuid_cb,.on_preemption_timer=firmware_timer_cb};
 return syle_vm_dispatch_exit(&handlers,info);
}
int main(void) {
 firmware_vm.vm_handle=17; firmware_vm.selected_ap=2; firmware_ap.last_reason=10;
 firmware_ap.execution.exit=(struct vm_exit_info){.cpu_id=2,.reason=10,.valid=CPU_EXIT_BASIC,.owner_cpu=7};
 assert(firmware_ap_dispatch_entry() && ap_calls==1 && !bsp_calls);
 assert(firmware_ap.entries==1 && firmware_ap.execution.native.resume==1);
 firmware_ap.last_reason=52;firmware_ap.execution.exit.reason=52;assert(firmware_ap_dispatch_entry()&&timers==1&&ap_calls==1);firmware_ap.last_reason=10;firmware_ap.execution.exit.reason=10;
 struct vm_exit_info info={.cpu_id=1,.reason=10,.owner_cpu=0};
 assert(firmware_cpuid_cb(&firmware_vm,&info)==VM_EXIT_FAULT && ap_calls==1);
 info.cpu_id=2; info.reason=12;
 assert(firmware_cpuid_cb(&firmware_vm,&info)==VM_EXIT_FAULT && ap_calls==1);
 info.reason=10;
 assert(firmware_cpuid_cb(0,&info)==VM_EXIT_FAULT && ap_calls==1);
 info.cpu_id=0;
 assert(firmware_cpuid_cb(&firmware_vm,&info)==VM_EXIT_CONTINUE && bsp_calls==1);
 firmware_vm.bsp.exit=(struct vm_exit_info){.cpu_id=0,.reason=10,.valid=CPU_EXIT_BASIC,.rip=0x1234,.vmcs=0x9000,.owner_cpu=7};
 assert(dispatch(10)&&bsp_calls==2);
 assert(!dispatch(12)&&bsp_calls==2);
 firmware_vm.bsp.exit.valid=0;assert(!dispatch(10)&&bsp_calls==2);
 firmware_ap.execution.exit.reason=12;
 assert(!firmware_ap_dispatch_entry()&&ap_calls==1&&failures==1);
 firmware_ap.execution.exit.reason=10;
 reject_router=true;
 assert(!firmware_ap_dispatch_entry() && ap_calls==1 && failures==2);
 reject_router=false; fail_handler=true;
 assert(!firmware_ap_dispatch_entry() && ap_calls==2 && failures>=2);
 puts("firmware dispatcher: BSP/AP routing, coordinator identity and rejection PASS");
}
