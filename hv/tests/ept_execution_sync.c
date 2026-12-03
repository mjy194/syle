/* Compile the production controller callbacks with deterministic CPU lanes. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#define SYLE_M2_HOST_PARALLEL
#define SYLE_M2_DUAL_VCPU
#define FMP_HOST_CPUS 3
#define FW_CPU_COUNT 3
#define FMP_SHOOTDOWN 1
struct firmware_memory { uint64_t eptp; };
struct state { bool host_dirty; };
struct firmware_vm {
 struct firmware_memory memory;
 struct { struct state state; } bsp;
 struct { struct { struct state state; } execution; } aps[2];
} firmware_vm;
struct host { struct { bool active; } cpu; };
struct fmp_cpu {
 struct { struct host host; } session;
 bool idle,fault,fail;
 unsigned submitted,waited,shootdowns;
};
static struct {
 struct { struct host host; struct {void *context;bool (*invept)(void*,uint64_t);} ops; } bsp;
 struct fmp_cpu aps[2];
 unsigned bsp_id,selected;
} host_pool;
static uint64_t lvn_armed_rip;
static unsigned controller_id,bsp_flushes;
static bool bsp_failure;
static bool fmp_idle(const struct fmp_cpu *ap){return ap->idle;}
static bool fmp_faulted(const struct fmp_cpu *ap){return ap->fault;}
static unsigned fmp_lapic_id(void){return controller_id;}
static void fmp_submit(struct fmp_cpu *ap,unsigned op,uint64_t root,uint64_t extra){
 assert(op==FMP_SHOOTDOWN&&root==firmware_vm.memory.eptp&&!extra&&ap->idle);
 ap->idle=false;++ap->submitted;
}
static bool fmp_wait(struct fmp_cpu *ap){
 assert(!ap->idle);ap->idle=true;++ap->waited;return !ap->fail;
}
static bool bsp_invept(void *context,uint64_t root){
 assert(!context&&root==firmware_vm.memory.eptp);++bsp_flushes;return !bsp_failure;
}
#include "ept_execution_callbacks.inc"
int main(void){
 firmware_vm.memory.eptp=0x10001e;
 host_pool.bsp.ops.invept=bsp_invept;host_pool.bsp.host.cpu.active=true;
 for(unsigned i=0;i<2;i++){host_pool.aps[i].idle=true;host_pool.aps[i].session.host.cpu.active=true;}
 host_pool.selected=2; /* Exited AP selection is legal on the controller. */
 assert(fmg_memory_quiescent(&firmware_vm,&firmware_vm.memory));
 assert(fmg_memory_invalidate(&firmware_vm,&firmware_vm.memory,firmware_vm.memory.eptp));
 assert(bsp_flushes==1&&host_pool.aps[0].waited==1&&host_pool.aps[1].waited==1);
 host_pool.aps[0].idle=false;
 assert(!fmg_memory_invalidate(&firmware_vm,&firmware_vm.memory,firmware_vm.memory.eptp)&&bsp_flushes==1);
 host_pool.aps[0].idle=true;host_pool.aps[0].fail=true;
 assert(!fmg_memory_invalidate(&firmware_vm,&firmware_vm.memory,firmware_vm.memory.eptp));
 assert(host_pool.aps[0].waited==2&&host_pool.aps[1].waited==2); // Drain every submitted lane on failure.
 host_pool.aps[0].fail=false;
 assert(fmg_memory_invalidate(&firmware_vm,&firmware_vm.memory,firmware_vm.memory.eptp));
 assert(host_pool.aps[0].waited==3&&host_pool.aps[1].waited==3);
 controller_id=1;assert(!fmg_memory_quiescent(&firmware_vm,&firmware_vm.memory));controller_id=0;
 firmware_vm.aps[1].execution.state.host_dirty=true;
 assert(!fmg_memory_quiescent(&firmware_vm,&firmware_vm.memory));
 firmware_vm.aps[1].execution.state.host_dirty=false;
 lvn_armed_rip=1;assert(!fmg_memory_quiescent(&firmware_vm,&firmware_vm.memory));lvn_armed_rip=0;
 assert(!fmg_memory_invalidate(&firmware_vm,&firmware_vm.memory,0x20001e));
 host_pool.bsp.host.cpu.active=false;host_pool.aps[1].session.host.cpu.active=false;
 unsigned before=bsp_flushes;
 assert(fmg_memory_invalidate(&firmware_vm,&firmware_vm.memory,firmware_vm.memory.eptp));
 assert(bsp_flushes==before&&host_pool.aps[0].waited==4&&host_pool.aps[1].waited==3);
 puts("EPT execution sync: controller exclusion, all-CPU acknowledgements, failure drain and VMXOFF lanes PASS");
}
