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
#if defined(SYLE_M2_HOST_PARALLEL)
static unsigned calls;
static bool good=true;
static enum vm_round_outcome fmg_round_failure(struct firmware_vm *vm,unsigned line){(void)vm;(void)line;return VM_ROUND_FAILED;}
#ifdef SYLE_M2_RUNTIME_PARALLEL
static bool fmp_runtime_group(void *result){assert(!result);calls++;return good;}
#else
static fmp_cpu_mask fmp_cpu_bit(unsigned id){return (fmp_cpu_mask)1<<id;}
static bool firmware_ap_step(void){calls++;return good;}
#ifdef SYLE_M2_WINDOWS
static bool vm_clock_sync(struct firmware_vm *vm){(void)vm;return good;}
static bool firmware_ap_group(fmp_cpu_mask mask,void *result){assert(mask==6&&!result);calls++;return good;}
#endif
#endif
#endif
#include "peer_stage.inc"
int main(void){
 struct firmware_vm vm={0};uint64_t used=1;
 assert(fmg_complete_peers(&vm,10,&used)==VM_ROUND_CONTINUE&&used==1);
 vm.smp.cycle_exit_pending=true;
#if defined(SYLE_M2_HOST_PARALLEL)
 vm.smp.cycle_parallel_l1=true;vm.smp.cycle_schedule_peers=true;
 vm.smp.cycle_parallel_aps=6;vm.smp.cycle_run_peers_after_receipt=true;
 vm.aps[0].runnable=vm.aps[1].runnable=true;
 assert(fmg_complete_peers(&vm,10,&used)==VM_ROUND_CONTINUE);
#if defined(SYLE_M2_RUNTIME_PARALLEL) || defined(SYLE_M2_WINDOWS)
 assert(calls==1);
#else
 assert(calls==2&&vm.selected_ap==1);
#endif
 calls=0;good=false;
 assert(fmg_complete_peers(&vm,10,&used)==VM_ROUND_FAILED);
 assert(vm.smp.cycle_exit_pending&&used==1);
 good=true;calls=0;vm.smp.cycle_exit_pending=false;
 assert(fmg_complete_peers(&vm,10,&used)==VM_ROUND_CONTINUE&&!calls);
#endif
 puts("peer stage: no-entry skip, deferred execution and failure retention PASS");
}
