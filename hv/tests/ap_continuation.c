#include "../../hvpp/vm/ap_runtime.h"
#include "../mach_profile.h"
#include "../../hvpp/vm/run.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define FW_CPU_COUNT 16
static struct {bool runnable;uint64_t last_reason,last_operand;unsigned tsc_sequence;
 struct {struct {struct {unsigned tpr;} irq;} lapic;} execution;} firmware_ap;
struct test_devices {struct {struct {bool poweroff;} pm;} pci;};
static struct test_devices devices;
struct test_backing {struct test_devices *state;};
static struct {struct syle_vm_handle vm_handle;unsigned selected_ap;bool nested_enabled;
 struct {bool handoff;unsigned scaled_ap_slots;} smp;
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
static bool linux_clock_read_exit(uint64_t reason){(void)reason;return clock_read;}
#ifdef SYLE_NESTED_VMX
static bool linux_nested_register_exit(uint64_t reason){return reason==23;}
#endif
static bool fail_prepare;
static bool firmware_ap_failure(const char *step,bool entered){(void)step;(void)entered;++failures;return false;}
static bool firmware_ap_prepare_entry(unsigned *vector){++prepares;*vector=33;return !fail_prepare;}
#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_RUNTIME_SMP)
struct lhc_sample {uint64_t tsc;};
static bool fail_sample;
static bool ap_reference(struct lhc_sample *out){out->tsc=firmware_vm.bsp.firmware_apic.reference+1000;return !fail_sample;}
#endif
#ifdef SYLE_RUNTIME_SMP
static bool firmware_ap_tsc_update(void){return true;}
#endif
bool syle_vm_ctx_repeat(struct syle_vm_handle handle,uint32_t limit,vm_run_slice_fn slice,void *context){
 assert(handle.owner==&firmware_vm&&limit==16);
 for(unsigned i=0;i<limit;i++){
  enum vm_round_outcome r=slice(context,i);
  if(r!=VM_ROUND_CONTINUE)return r==VM_ROUND_YIELD;
 }
 return true;
}
#include "continuation.inc"
static void reset(void){
 memset(&firmware_vm,0,sizeof firmware_vm);memset(&firmware_ap,0,sizeof firmware_ap);memset(&devices,0,sizeof devices);
 firmware_vm.vm_handle.owner=&firmware_vm;static struct test_backing device_backing;
 device_backing.state=&devices;firmware_vm.devices=&device_backing;
 firmware_vm.smp.handoff=true;firmware_ap.runnable=true;firmware_ap.last_reason=52;
 runs=collects=dispatches=prepares=failures=received_vector=0;fail_collect=fail_dispatch=clock_read=false;
#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_RUNTIME_SMP)
 fail_prepare=fail_sample=false;
#endif
}
int main(void){
 reset();assert(firmware_ap_dispatch_burst(false,32)&&runs==1&&collects==1&&dispatches==1&&received_vector==32);
 reset();assert(firmware_ap_dispatch_burst(true,32)&&!runs&&!collects&&dispatches==1);
 reset();clock_read=true;assert(firmware_ap_dispatch_burst(false,32)&&runs==4&&dispatches==4&&received_vector==0);
 reset();fail_collect=true;assert(!firmware_ap_dispatch_burst(false,32)&&runs==1&&!dispatches);
 reset();fail_dispatch=true;assert(!firmware_ap_dispatch_burst(true,32)&&!runs&&dispatches==1);
#ifdef SYLE_NESTED_VMX
 reset();firmware_vm.nested_enabled=true;firmware_vm.nested[0].vmcs.active=true;firmware_ap.last_reason=23;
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
