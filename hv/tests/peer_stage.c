#include "../core/firmware_smp.h"
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "../../hvpp/vm/run.h"
#include "../core/firmware_vm.h"
#include "../core/firmware_ap.h"
#define FW_CPU_COUNT 5
#define FMP_HOST_CPUS 2
#define STAGE_TEST_PEER
#include "uefi_stage_fixture.h"

#if defined(SYLE_HOST_PARALLEL)
static unsigned calls;
static bool good=true;
#endif
struct syle_uefi_round_caps syle_round_capabilities(const struct firmware_vm *vm){
 (void)vm;
#if defined(SYLE_RUNTIME_PARALLEL)
 return (struct syle_uefi_round_caps){.count=FW_CPU_COUNT,.host_cpus=FMP_HOST_CPUS,.runtime_parallel=true};
#elif defined(SYLE_HOST_PARALLEL)
 return (struct syle_uefi_round_caps){.count=FW_CPU_COUNT,.fixed_parallel=true,
#ifdef SYLE_WINDOWS_GUEST
 .group_deferred=true,
#endif
 };
#else
 return (struct syle_uefi_round_caps){0};
#endif
}
bool syle_round_step_peer(struct firmware_vm *vm){
 (void)vm;
#if defined(SYLE_HOST_PARALLEL) && !defined(SYLE_RUNTIME_PARALLEL)
 calls++;return good;
#else
 return false;
#endif
}
bool syle_round_run_runtime_group(struct firmware_vm *vm){
 (void)vm;
#ifdef SYLE_RUNTIME_PARALLEL
 calls++;return good;
#else
 return false;
#endif
}
bool syle_round_run_fixed_group(struct firmware_vm *vm,uint64_t low,uint64_t high){
 (void)vm;(void)low;(void)high;
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 assert(low==6&&!high);calls++;return good;
#else
 return false;
#endif
}
static enum vm_round_outcome dispatch_stage(struct firmware_vm *vm,uint64_t *used){
 struct vm_run_ops ops;
 assert(syle_uefi_round_bind(vm,&ops));
 return ops.stages[4](ops.context,10,used);
}
int main(void){
 struct firmware_ap_cpu aps[FW_CPU_COUNT-1]={0};
 struct firmware_vm vm={.aps=aps};uint64_t used=1;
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
