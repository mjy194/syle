#include "../../hvpp/vm/run.h"
#include <assert.h>
#include <stdio.h>
#define SYLE_NESTED_VMX
#define SYLE_GUEST_SMP
struct firmware_vm {
 struct {struct {unsigned resume,entry_status;} native;struct lvs_state state;struct lvs_ops state_ops;struct vm_exit_info exit;} bsp;
 struct {bool cycle_exit_pending,cycle_clock_burst;uint64_t cycle_exit_reason;} smp;
 struct syle_vm_handle vm_handle;
};
static struct {struct {struct {struct {uint64_t page;} vmcs;} host;} bsp;} host_pool;
static uint64_t fmg_observed,reason=23;
static bool events=true,read_ok=true,dispatch_ok=true;
static unsigned entries,dispatches,burst_calls;
static enum lvs_result next_result=LVS_EXIT;
static bool rd(unsigned field,uint64_t *value){assert(field==0x4402);*value=reason;return read_ok;}
static bool linux_nested_register_exit(uint64_t r){return r==23||r==25;}
static bool linux_clock_read_exit(uint64_t r){return r==16;}
static bool dispatch(uint64_t r){assert(r==23||r==16);dispatches++;return dispatch_ok;}
static bool firmware_vcpu_entry_events_valid(void *cpu){(void)cpu;return events;}
static bool safe(void){return true;}
static void fatal(void){assert(false);}
static enum lvs_result firmware_run_cpu(unsigned id,unsigned owner,struct lvs_state *state,const struct lvs_ops *ops,void *exec,void *ctx){
 assert(!id&&!owner&&state&&ops&&!exec&&!ctx);entries++;return next_result;
}
bool syle_vm_ctx_burst(struct syle_vm_handle handle,const struct vm_burst_ops *ops,uint32_t limit,uint64_t *observed,uint64_t *consumed){
 assert(handle.owner&&ops&&limit==3&&observed==&fmg_observed&&consumed);burst_calls++;return dispatch_ok;
}
#include "uefi_stage_fixture.h"
#include "burst_adapters.inc"
static enum vm_round_outcome clock_stage(struct firmware_vm *vm,uint64_t *used){
 struct syle_uefi_round_io io=stage_fixture(vm);
 struct vm_run_ops ops;
 io.clock_burst=fmg_clock_burst;
 io.has_pending_exit=fmg_has_pending_exit;
 assert(syle_uefi_round_build(&io,&ops));
 return ops.stages[3](ops.context,1,used);
}
int main(void){
 struct firmware_vm vm={0};vm.vm_handle.owner=&vm;vm.bsp.native.entry_status=1;
 uint64_t consumed=1;enum lvs_result result=LVS_EXIT;
 struct fmg_nested_burst b={&vm,&result,2,&consumed,0};
 assert(fmg_nested_burst_eligible(&b)&&b.reason==23);
 assert(fmg_nested_burst_dispatch(&b)&&dispatches==1);
 consumed=2;assert(!fmg_nested_burst_eligible(&b));consumed=1;
 read_ok=false;assert(!fmg_nested_burst_eligible(&b));read_ok=true;
 next_result=LVS_BAD_STATE;
 assert(fmg_nested_burst_enter(&b)&&entries==1&&result==LVS_BAD_STATE);
 assert(!fmg_nested_burst_eligible(&b));
 events=false;assert(!fmg_nested_burst_enter(&b)&&entries==1);events=true;
 vm.smp.cycle_exit_reason=16;assert(fmg_clock_burst_eligible(&vm));
 assert(fmg_clock_burst_dispatch(&vm)&&dispatches==2);
 assert(!fmg_clock_burst_enter(&vm));
 assert(clock_stage(&vm,&consumed)==VM_ROUND_CONTINUE&&!burst_calls);
 vm.smp.cycle_exit_pending=vm.smp.cycle_clock_burst=true;
 assert(clock_stage(&vm,&consumed)==VM_ROUND_CONTINUE&&burst_calls==1);
 dispatch_ok=false;
 assert(clock_stage(&vm,&consumed)==VM_ROUND_FAILED&&burst_calls==2);
 puts("burst adapters: budget, non-exit receipt continuation and clock-stage admission PASS");
}
