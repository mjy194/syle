#include "../../hvpp/vm/ap_runtime.h"
#include "../../hvpp/vm/entry_adapters.h"
#include "firmware_vm_fixture.h"
#include <assert.h>
#include <stdio.h>
VM_TEST_FIXTURE(firmware_vm,0);
static struct firmware_ap_cpu firmware_ap;
static unsigned reads,writes,fail;
static uint32_t bad_field;
static uint64_t vector,interruption,entry,entry_error;
static bool clearing;
static bool rd(uint32_t field,uint64_t *value){
 reads++;
 switch(field){
 case 0x4016:*value=entry;break;
 case 0x6820:*value=0x202;break;
 case 0x4018:*value=entry_error;break;
 case 0x401a:*value=0;break;
 case 0x4408:*value=vector;break;
 case 0x4404:*value=interruption;break;
 default:assert(false);
 }
 return field!=bad_field;
}
static bool pic_write(void *ctx,uint32_t field,uint64_t value){
 (void)ctx;
 const uint32_t stage_fields[]={0x6820,0x4018,0x401a,0x4016};
 const uint64_t stage_values[]={0x10202,0,0,0x80000b0d};
 const uint32_t clear_fields[]={0x4016,0x4018,0x401a};
 assert(writes<(clearing?3u:4u));
 assert(field==(clearing?clear_fields[writes]:stage_fields[writes]));
 assert(value==(clearing?0:stage_values[writes]));
 return ++writes!=fail;
}
#ifdef SYLE_DEBUG_L1_PF
static bool debug_pf_control(struct firmware_vcpu_execution *vcpu){return !vcpu->debug_pf.failed&&!vcpu->debug_pf.busy;}
#endif
static unsigned lapic_calls;
static bool firmware_ap_failure(const char *step,bool current){(void)step;assert(!current);return false;}
static bool linux_lapic_before(unsigned id,unsigned *value){(void)id;lapic_calls++;*value=32;return true;}
static bool firmware_exception_read(void *ctx,uint32_t field,uint64_t *value){(void)ctx;return rd(field,value);}
static bool firmware_ap_msr_gp(void){
 const struct syle_ap_event_ops ops={.read=firmware_exception_read,.write=pic_write};
 return syle_ap_msr_gp(&firmware_ap.execution,firmware_vm.smp.handoff,&ops);
}
bool syle_vm_host_safe(void){return true;}
void syle_vm_host_fatal(void){assert(false);}
bool firmware_ap_burst_failure(const char *step,bool current){
 if(current){assert(step);return false;}
 return firmware_ap_failure(step,current);
}
uint32_t syle_hv_selected_lane(void){return 0;}
bool syle_hv_read_lane(uint32_t lane,uint32_t field,uint64_t *value){(void)lane;return rd(field,value);}
bool syle_hv_write_lane(uint32_t lane,uint32_t field,uint64_t value){(void)lane;return pic_write(NULL,field,value);}
bool firmware_ap_entry_lapic_accepted(unsigned id,unsigned vector){(void)id;(void)vector;assert(false);return false;}
bool firmware_ap_entry_sync_paging(struct cpu_control_state *mode){(void)mode;assert(false);return false;}
bool firmware_ap_entry_lapic_before(unsigned id,unsigned *value){return linux_lapic_before(id,value);}
bool firmware_ap_entry_debug_control(struct firmware_vcpu_execution *cpu){
#ifdef SYLE_DEBUG_L1_PF
 return debug_pf_control(cpu);
#else
 (void)cpu;assert(false);return false;
#endif
}
static bool firmware_ap_gp_complete(void){
 return syle_ap_collect_exit_native(&firmware_ap,firmware_vm.selected_ap,LVS_EXIT,0,false,false);
}
static bool firmware_ap_prepare_entry(unsigned *vector){
 return syle_ap_prepare_event_native(&firmware_ap.execution,firmware_vm.selected_ap,firmware_vm.smp.handoff,
#ifdef SYLE_DEBUG_L1_PF
    true,
#else
    false,
#endif
    vector);
}
static void reset(void){
 firmware_ap=(struct firmware_ap_cpu){0};vm_test_reset(&firmware_vm,0);
 firmware_vm.smp.handoff=true;firmware_ap.execution.mode.ia32e=true;
 firmware_vm.selected_ap=1;firmware_ap.page=0x1000;
 firmware_ap.execution.native.entry_status=1;
 firmware_ap.execution.exit=(struct vm_exit_info){.cpu_id=1,.vmcs=0x1000,.reason=52,.valid=CPU_EXIT_BASIC|CPU_EXIT_EVENTS};
 lapic_calls=0;reads=writes=fail=bad_field=0;vector=interruption=entry=entry_error=0;clearing=false;
}
int main(void){
 for(unsigned at=0;at<=4;at++){
  reset();fail=at;
  assert(firmware_ap_msr_gp()==(at==0));
  assert(writes==(at?at:4)&&firmware_ap.execution.gp.failed==(at!=0));
  assert(firmware_ap.execution.gp.pending==(at==0));
  assert(!firmware_vm.bsp.gp.pending&&!firmware_vm.bsp.gp.failed);
  assert(!firmware_ap_msr_gp()&&reads==2);
 }
 for(unsigned at=0;at<=3;at++){
  reset();clearing=true;fail=at;firmware_ap.execution.gp.pending=true;
  assert(firmware_ap_gp_complete()==(at==0));
  assert(writes==(at?at:3)&&firmware_ap.execution.gp.pending==(at!=0));
  assert(firmware_ap.execution.gp.failed==(at!=0));
  assert(!firmware_vm.bsp.gp.failed);
 }
 for(unsigned condition=0;condition<6;condition++){
  reset();clearing=true;firmware_ap.execution.gp.pending=true;
  switch(condition){
   case 0:firmware_ap.execution.exit.valid=CPU_EXIT_BASIC;break;
   case 1:firmware_ap.execution.exit.cpu_id=2;break;
   case 2:firmware_ap.execution.exit.vectoring=0x80000b0d;break;
   case 3:firmware_ap.execution.exit.interruption=0x80000b0e;break;
   case 4:firmware_ap.execution.exit.vmcs=0x2000;break;
   case 5:firmware_ap.execution.exit.reason=1u<<31;break;
  }
  assert(!firmware_ap_gp_complete()&&!writes&&firmware_ap.execution.gp.pending);
 }
 reset();firmware_vm.smp.handoff=false;assert(!firmware_ap_msr_gp()&&!reads);
 reset();firmware_ap.execution.mode.ia32e=false;assert(!firmware_ap_msr_gp()&&!reads);
 reset();entry=0x80000020;assert(!firmware_ap_msr_gp()&&!writes);
 reset();unsigned injected=123;
 assert(firmware_ap_prepare_entry(&injected)&&injected==32&&lapic_calls==1);
 reset();firmware_ap.execution.gp.pending=true;entry=0x80000b0d;injected=123;
 assert(firmware_ap_prepare_entry(&injected)&&!injected&&!lapic_calls);
 entry=0x80000b0e;assert(!firmware_ap_prepare_entry(&injected)&&!lapic_calls);
 firmware_ap.execution.gp.failed=true;
 assert(!firmware_ap_prepare_entry(&injected)&&!lapic_calls);
 reset();firmware_ap.execution.gp.busy=true;
 assert(!firmware_ap_prepare_entry(&injected)&&!lapic_calls);
#ifdef SYLE_DEBUG_L1_PF
 reset();firmware_ap.execution.debug_pf.pending=true;firmware_ap.execution.debug_pf.error=5;
 entry=0x80000b0e;entry_error=5;injected=123;
 assert(firmware_ap_prepare_entry(&injected)&&!injected&&!lapic_calls);
 entry_error=4;assert(!firmware_ap_prepare_entry(&injected)&&!lapic_calls);
 entry_error=5;entry=0x80000b0d;assert(!firmware_ap_prepare_entry(&injected)&&!lapic_calls);
#endif
 reset();firmware_ap.execution.gp.pending=true;firmware_ap.execution.event_commit.vector=0x50;
 assert(!firmware_ap_prepare_entry(&injected)&&!reads&&!lapic_calls);
 reset();firmware_ap.execution.event_commit.failed=true;
 assert(!firmware_ap_prepare_entry(&injected)&&!reads&&!lapic_calls);
 puts("AP GP: shared submission/completion, retained failure, exit-field admission and BSP isolation PASS");
}
