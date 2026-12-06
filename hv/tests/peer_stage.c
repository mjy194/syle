#include "../core/firmware_smp.h"
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "../../hvpp/vm/run.h"
#define FW_CPU_COUNT 5
#define FMP_HOST_CPUS 2
typedef __uint128_t fmp_cpu_mask;
struct firmware_vm {
 struct firmware_smp_state smp;
 struct {bool runnable;} aps[FW_CPU_COUNT-1];
 unsigned selected_ap;
};
#if defined(SYLE_HOST_PARALLEL)
static unsigned calls;
static bool good=true;
#ifdef SYLE_RUNTIME_PARALLEL
static bool fmp_runtime_group(void *result){assert(!result);calls++;return good;}
#else
static bool fmg_step_peer(void *ctx){(void)ctx;calls++;return good;}
static void fmg_select_peer(void *ctx,unsigned id){((struct firmware_vm *)ctx)->selected_ap=id;}
#ifdef SYLE_WINDOWS_GUEST
static bool vm_clock_sync(struct firmware_vm *vm){(void)vm;return good;}
static bool firmware_ap_group(fmp_cpu_mask mask,void *result){assert(mask==6&&!result);calls++;return good;}
#endif
#endif
#endif
#include "uefi_stage_fixture.h"
#ifdef SYLE_RUNTIME_PARALLEL
static bool fmg_run_runtime_group(void *ctx){(void)ctx;return fmp_runtime_group(NULL);}
#elif defined(SYLE_HOST_PARALLEL) && defined(SYLE_GUEST_SMP)
static bool fmg_peer_runnable(void *ctx,unsigned id){return ((struct firmware_vm *)ctx)->aps[id-1].runnable;}
#ifdef SYLE_WINDOWS_GUEST
static bool fmg_run_receipt_group(void *ctx,uint64_t low,uint64_t high){
#ifdef SYLE_TRACE_WINDOWS_IPI
 win_post_receipt_group=true;
#endif
 if(!vm_clock_sync(ctx)||!firmware_ap_group(((fmp_cpu_mask)high<<64)|low,NULL))return false;
#ifdef SYLE_TRACE_WINDOWS_IPI
 win_post_receipt_group=false;
#endif
 return true;
}
#endif
#endif
static void fmg_peer_completion(void *ctx,struct syle_uefi_peer_completion *plan){
 struct firmware_vm *vm=ctx;
 (void)vm;(void)plan;
#ifdef SYLE_RUNTIME_PARALLEL
 const struct syle_peer_completion_ops ops={
  .host_cpus=FMP_HOST_CPUS,.count=FW_CPU_COUNT,.run_runtime_group=fmg_run_runtime_group,
 };
 syle_plan_peer_completion(&vm->smp,plan,&ops);
#elif defined(SYLE_HOST_PARALLEL) && defined(SYLE_GUEST_SMP)
 const struct syle_peer_completion_ops ops={
  .count=FW_CPU_COUNT,.select=fmg_select_peer,.runnable=fmg_peer_runnable,.step=fmg_step_peer,
#ifdef SYLE_WINDOWS_GUEST
  .group=fmg_run_receipt_group,
#endif
 };
 syle_plan_peer_completion(&vm->smp,plan,&ops);
#endif
}



static bool pending_exit(void *ctx) { return ((struct firmware_vm *)ctx)->smp.cycle_exit_pending; }
bool syle_vm_ctx_burst(struct syle_vm_handle h,const struct vm_burst_ops *o,uint32_t limit,uint64_t *n,uint64_t *used){
 (void)h;(void)o;(void)limit;(void)n;(void)used;assert(false);return false;
}
static enum vm_round_outcome dispatch_stage(struct firmware_vm *vm,uint64_t *used){
 struct syle_uefi_round_io io=stage_fixture(vm);
 struct vm_run_ops ops;
 io.has_pending_exit=pending_exit;
 io.peer_completion=fmg_peer_completion;
 assert(syle_uefi_round_build(&io,&ops));
 return ops.stages[4](ops.context,10,used);
}
int main(void){
 struct firmware_vm vm={0};uint64_t used=1;
 assert(dispatch_stage(&vm,&used)==VM_ROUND_CONTINUE&&used==1);
 vm.smp.cycle_exit_pending=true;
#if defined(SYLE_HOST_PARALLEL)
 vm.smp.cycle_parallel_l1=true;vm.smp.cycle_schedule_peers=true;
 vm.smp.cycle_parallel_aps=6;vm.smp.cycle_run_peers_after_receipt=true;
 vm.aps[0].runnable=vm.aps[1].runnable=true;
 assert(dispatch_stage(&vm,&used)==VM_ROUND_CONTINUE);
#if defined(SYLE_RUNTIME_PARALLEL) || defined(SYLE_WINDOWS_GUEST)
 assert(calls==1);
#else
 assert(calls==2&&vm.selected_ap==1);
#endif
 calls=0;good=false;
 assert(dispatch_stage(&vm,&used)==VM_ROUND_FAILED);
 assert(vm.smp.cycle_exit_pending&&used==1);
 good=true;calls=0;vm.smp.cycle_exit_pending=false;
 assert(dispatch_stage(&vm,&used)==VM_ROUND_CONTINUE&&!calls);
#endif
 puts("peer stage: no-entry skip, deferred execution and failure retention PASS");
}
