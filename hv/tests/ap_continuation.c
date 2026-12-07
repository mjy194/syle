#include "../../hvpp/vm/ap_runtime.h"
#include "../mach_profile.h"
#include "../../hvpp/vm/run.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define FW_CPU_COUNT 16
#include "../core/firmware_ap.h"
static struct firmware_ap_cpu firmware_ap;
struct test_devices {struct {struct {bool poweroff;} pm;} pci;};
static struct test_devices devices;
struct test_backing {struct test_devices *state;};
static struct {struct syle_vm_handle vm_handle;unsigned selected_ap;bool nested_enabled;
 struct {bool handoff;uint64_t scaled_ap_slots;} smp;
 struct {struct {uint64_t reference;} firmware_apic;} bsp;
 struct {bool reboot;} platform_control;
 struct test_backing *devices;
 struct {struct {bool active;} vmcs;} nested[2];} firmware_vm;
static unsigned runs,collects,dispatches,prepares,failures;
static unsigned received_vector;
static bool fail_collect,fail_dispatch,clock_read;
#define FW_AP_RUN() (++runs, LVS_EXIT)
static bool firmware_ap_collect_exit(enum lvs_result result,unsigned vector){assert(result==LVS_EXIT);++collects;received_vector=vector;return !fail_collect;}
static bool firmware_ap_dispatch_entry(void){++dispatches;return !fail_dispatch;}
uint32_t syle_hv_selected_lane(void){return 0;}
bool syle_hv_read_lane(uint32_t lane,uint32_t field,uint64_t *out){
 (void)lane;
 switch(field){
 case 0x6820:*out=clock_read?0:0x200;return true;
 case 0x2400:*out=0xfed000f0;return true;
 case 0x6400:*out=1;return true;
 case 0x440e:*out=1u<<10;return true;
 default:return false;
 }
}
static bool fail_prepare;
bool firmware_ap_burst_failure(const char *step,bool entered){(void)step;(void)entered;++failures;return false;}
bool firmware_ap_prepare_entry(unsigned *vector){++prepares;*vector=33;return !fail_prepare;}
#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_RUNTIME_SMP)
struct lhc_sample {uint64_t tsc;};
static bool fail_sample;
static bool ap_reference(struct lhc_sample *out){out->tsc=firmware_vm.bsp.firmware_apic.reference+1000;return !fail_sample;}
#endif
#ifdef SYLE_RUNTIME_SMP
static bool fail_update;
static bool firmware_ap_tsc_update(void){return !fail_update;}
#endif
bool syle_vm_ctx_repeat(struct syle_vm_handle handle,uint32_t limit,vm_run_slice_fn slice,void *context){
 assert(handle.owner==&firmware_vm&&limit==16);
 for(unsigned i=0;i<limit;i++){
  enum vm_round_outcome r=slice(context,i);
  if(r!=VM_ROUND_CONTINUE)return r==VM_ROUND_YIELD;
 }
 return true;
}
bool firmware_ap_burst_collect(unsigned vector){return firmware_ap_collect_exit(FW_AP_RUN(),vector);}
bool firmware_ap_burst_dispatch(void){return firmware_ap_dispatch_entry();}
bool firmware_ap_burst_update(void){
#ifdef SYLE_RUNTIME_SMP
 return firmware_ap_tsc_update();
#else
 return true;
#endif
}
bool firmware_ap_burst_nested(void){
#ifdef SYLE_NESTED_VMX
 return firmware_vm.nested_enabled&&firmware_vm.nested[firmware_vm.selected_ap].vmcs.active;
#else
 return false;
#endif
}
bool firmware_ap_burst_stopping(void){
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
 return firmware_vm.platform_control.reboot||firmware_vm.devices->state->pci.pm.poweroff;
#else
 return false;
#endif
}
bool firmware_ap_burst_clock(uint64_t *value){
#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_RUNTIME_SMP)
 struct lhc_sample sample;
 if(!ap_reference(&sample))return false;
 *value=sample.tsc;return true;
#else
 (void)value;
 return false;
#endif
}
static bool firmware_ap_dispatch_burst(bool collected,unsigned vector){
 const struct syle_mach_profile *profile=syle_mach_active_profile();
 return syle_ap_run_burst(firmware_vm.vm_handle,&firmware_ap,&firmware_vm.smp.handoff,FW_CPU_COUNT,
   &firmware_vm.bsp.firmware_apic.reference,
#ifdef SYLE_RUNTIME_SMP
   &firmware_vm.smp.scaled_ap_slots,
#else
   NULL,
#endif
   profile->win_guest_policy,profile->runtime_smp,collected,vector);
}
static void reset(void){
 memset(&firmware_vm,0,sizeof firmware_vm);memset(&firmware_ap,0,sizeof firmware_ap);memset(&devices,0,sizeof devices);
 firmware_vm.vm_handle.owner=&firmware_vm;static struct test_backing device_backing;
 device_backing.state=&devices;firmware_vm.devices=&device_backing;
 firmware_vm.smp.handoff=true;firmware_ap.runnable=true;firmware_ap.last_reason=52;
 runs=collects=dispatches=prepares=failures=received_vector=0;fail_collect=fail_dispatch=clock_read=false;
#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_RUNTIME_SMP)
 fail_prepare=fail_sample=false;
#endif
#ifdef SYLE_RUNTIME_SMP
 fail_update=false;
#endif
}
int main(void){
 reset();assert(firmware_ap_dispatch_burst(false,32)&&runs==1&&collects==1&&dispatches==1&&received_vector==32);
 reset();assert(firmware_ap_dispatch_burst(true,32)&&!runs&&!collects&&dispatches==1);
 reset();clock_read=true;firmware_ap.last_reason=16;
 assert(firmware_ap_dispatch_burst(false,32));
#ifdef SYLE_RUNTIME_SMP
 assert(runs==5&&dispatches==5&&received_vector==33);
#else
 assert(runs==4&&dispatches==4&&received_vector==0);
#endif
 reset();fail_collect=true;assert(!firmware_ap_dispatch_burst(false,32)&&runs==1&&!dispatches);
 reset();fail_dispatch=true;assert(!firmware_ap_dispatch_burst(true,32)&&!runs&&dispatches==1);
#ifdef SYLE_RUNTIME_SMP
 reset();fail_update=true;assert(!firmware_ap_dispatch_burst(false,32)&&failures==1&&!runs&&!dispatches);
 reset();firmware_ap.tsc_sequence=1;
 assert(firmware_ap_dispatch_burst(false,32)&&firmware_vm.smp.scaled_ap_slots==1);
#endif
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
 reset();devices.pci.pm.poweroff=true;firmware_ap.last_reason=48;firmware_ap.last_operand=0xfed00000;
 assert(firmware_ap_dispatch_burst(true,0)&&dispatches==1&&!runs&&!prepares);
#endif
#ifdef SYLE_NESTED_VMX
 reset();clock_read=true;firmware_vm.nested_enabled=true;firmware_vm.nested[0].vmcs.active=true;firmware_ap.last_reason=23;
 assert(firmware_ap_dispatch_burst(false,0)&&runs==16&&dispatches==16);
#endif
#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_RUNTIME_SMP)
 reset();firmware_ap.last_reason=48;firmware_ap.last_operand=0xfed00000;fail_sample=true;
 assert(!firmware_ap_dispatch_burst(false,0)&&dispatches==1&&failures==1&&!prepares);
 reset();firmware_ap.last_reason=48;firmware_ap.last_operand=0xfed00000;fail_prepare=true;
 assert(!firmware_ap_dispatch_burst(false,0)&&dispatches==1&&prepares==1);
#endif
 puts("AP continuation: precollected receipt, vector consumption, bounded policy and failure ordering PASS");
}
