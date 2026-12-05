#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "../../hvpp/vm/run.h"
#define FW_CPU_COUNT 5
#define FMP_HOST_CPUS 2
typedef __uint128_t fmp_cpu_mask;
struct firmware_vm {
 struct {
  bool cycle_exit_pending,cycle_parallel_l1,cycle_schedule_peers,cycle_run_peers_after_receipt,local_ap_turn;
  fmp_cpu_mask cycle_parallel_aps;
 } smp;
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
#include "peer_stage.inc"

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
