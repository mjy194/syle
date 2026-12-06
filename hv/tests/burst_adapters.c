#include "../../hvpp/vm/firmware_burst.h"
#include "../core/firmware_vm.h"
#include "../../hvpp/vm/run.h"
#include <assert.h>
#include <stdio.h>
#define SYLE_NESTED_VMX
#define SYLE_GUEST_SMP
static struct {struct {struct {struct {uint64_t page;} vmcs;} host;} bsp;} host_pool;
static uint64_t fmg_observed,reason=23;
static bool events=true,read_ok=true,dispatch_ok=true;
static unsigned entries,dispatches,burst_calls;
static enum lvs_result next_result=LVS_EXIT;
static bool rd(unsigned field,uint64_t *value){assert(field==0x4402);*value=reason;return read_ok;}
static bool linux_nested_register_exit(uint64_t r){return r==23||r==25;}
static bool linux_clock_read_exit(uint64_t r){return r==16;}
static bool dispatch(uint64_t r){assert(r==23||r==16);dispatches++;return dispatch_ok;}
static bool fixture_admit(const struct firmware_vcpu_execution *cpu){(void)cpu;return events;}
static bool safe(void){return true;}
static void fatal(void){assert(false);}
static enum lvs_result firmware_run_cpu(unsigned id,unsigned owner,struct lvs_state *state,const struct lvs_ops *ops,void *exec,void *ctx){
 assert(!id&&!owner&&state&&ops&&!exec&&!ctx);entries++;return next_result;
}
bool syle_vm_ctx_burst(struct syle_vm_handle handle,const struct vm_burst_ops *ops,uint32_t limit,uint64_t *observed,uint64_t *consumed){
 assert(handle.owner&&ops&&limit==3&&observed==&fmg_observed&&consumed);burst_calls++;return dispatch_ok;
}
#include "uefi_stage_fixture.h"
static enum lvs_result fmg_burst_enter_cpu(struct lvs_state *bank,const struct lvs_ops *ops){
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
 return win_run(0,bank,ops);
#else
 return firmware_run_cpu(0,0,bank,ops,0,0);
#endif
}
struct fmg_nested_burst {
 struct firmware_vm *vm;
 enum lvs_result *result;
 uint64_t remaining,*consumed,reason;
};
static bool fmg_nested_burst_eligible(void *context){
 struct fmg_nested_burst *b=context;
 return syle_nested_burst_eligible(*b->result,b->vm->bsp.native.entry_status,*b->consumed,b->remaining,
                                   &b->reason,rd,
#ifdef SYLE_GUEST_SMP
                                   linux_nested_register_exit
#else
                                   0
#endif
 );
}
static bool fmg_nested_burst_dispatch(void *context){
 return dispatch(((struct fmg_nested_burst *)context)->reason);
}
static bool fmg_nested_burst_enter(void *context){
 struct fmg_nested_burst *b=context;
 const struct syle_burst_entry_ops ops={
  .admit=fixture_admit,.enter=fmg_burst_enter_cpu,.safe=safe,.fatal=fatal,
 };
 return syle_nested_burst_enter(&b->vm->bsp,b->result,&ops);
}
#ifdef SYLE_GUEST_SMP
static bool fmg_clock_burst_eligible(void *context){
 struct firmware_vm *vm=context;
 return linux_clock_read_exit(vm->smp.cycle_exit_reason);
}
static bool fmg_clock_burst_dispatch(void *context){
 struct firmware_vm *vm=context;
 return dispatch(vm->smp.cycle_exit_reason);
}
#ifdef SYLE_WINDOWS_GUEST
static void fmg_burst_readback(void){
 if(firmware_vm.interrupts.active)win_tpr_readback(bsp_clock_readback);
}
#endif
static bool fmg_clock_burst_enter(void *context){
 const struct syle_burst_entry_ops ops={
  .admit=fixture_admit,.enter=fmg_burst_enter_cpu,.safe=safe,.fatal=fatal,
#ifdef SYLE_WINDOWS_GUEST
  .sync_paging=win_sync_paging,.readback=fmg_burst_readback,
#endif
 };
 return syle_clock_burst_enter(context,host_pool.bsp.host.vmcs.page,&ops);
}
#endif
static bool fmg_clock_burst(void *context,struct syle_vm_handle *handle,struct vm_burst_ops *ops,uint64_t **observed){
#ifdef SYLE_GUEST_SMP
 const struct vm_burst_ops binding={context,fmg_clock_burst_eligible,fmg_clock_burst_dispatch,fmg_clock_burst_enter};
 return syle_clock_burst_build(context,handle,ops,observed,&fmg_observed,&binding);
#else
 (void)context;(void)handle;(void)ops;(void)observed;
 return false;
#endif
}
static bool fmg_has_pending_exit(void *ctx){
 return ((struct firmware_vm *)ctx)->smp.cycle_exit_pending;
}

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
