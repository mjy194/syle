/* Exercise the production synchronization policy with deterministic CPU lanes. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "../../hvpp/hv/host/host_parallel.h"
#define SYLE_HOST_PARALLEL
#define SYLE_GUEST_SMP
#define FMP_HOST_CPUS 3
#define FW_CPU_COUNT 3
#define FMP_SHOOTDOWN 1
struct firmware_memory { uint64_t eptp; };
struct state { bool host_dirty; };
static struct firmware_memory memory_backing;
struct firmware_vm {
 struct firmware_memory *memory;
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
static bool bsp_failure,deactivate_on_submit;
static bool fmp_idle(const struct fmp_cpu *ap){return ap->idle;}
static bool fmp_faulted(const struct fmp_cpu *ap){return ap->fault;}
static unsigned fmp_lapic_id(void){return controller_id;}
static void fmp_submit(struct fmp_cpu *ap,unsigned op,uint64_t root,uint64_t extra){
 assert(op==FMP_SHOOTDOWN&&root==firmware_vm.memory->eptp&&!extra&&ap->idle);
 ap->idle=false;++ap->submitted;
 if(deactivate_on_submit)ap->session.host.cpu.active=false;
}
static bool fmp_wait(struct fmp_cpu *ap){
 assert(!ap->idle);ap->idle=true;++ap->waited;return !ap->fail;
}
static bool bsp_invept(void *context,uint64_t root){
 assert(!context&&root==firmware_vm.memory->eptp);++bsp_flushes;return !bsp_failure;
}
static bool test_ap_idle(void *c,unsigned i){(void)c;return fmp_idle(&host_pool.aps[i]);}
static bool test_ap_active(void *c,unsigned i){(void)c;return host_pool.aps[i].session.host.cpu.active;}
static bool test_bsp_invept(void *c,uint64_t root){(void)c;return host_pool.bsp.ops.invept(host_pool.bsp.ops.context,root);}
static void test_submit(void *c,unsigned i,uint64_t root){(void)c;fmp_submit(&host_pool.aps[i],FMP_SHOOTDOWN,root,0);}
static bool test_wait(void *c,unsigned i){(void)c;return fmp_wait(&host_pool.aps[i]);}
static void test_ack(void *c,unsigned i){(void)c;++host_pool.aps[i].shootdowns;}
static bool fmp_shared_invept(void){
 const struct syle_hp_invept_ops ops={0,test_ap_idle,test_ap_active,test_bsp_invept,test_submit,test_wait,test_ack};
 return syle_hp_shared_invept(FMP_HOST_CPUS-1,host_pool.bsp.host.cpu.active,firmware_vm.memory->eptp,&ops);
}
#include "../../hvpp/vm/vmem/execution_sync.h"
static bool controller_ready(void *ctx){(void)ctx;return host_pool.bsp_id==fmp_lapic_id();}
static bool host_ap_ready(void *ctx,unsigned i){(void)ctx;return fmp_idle(&host_pool.aps[i])&&!fmp_faulted(&host_pool.aps[i]);}
static bool guest_ap_dirty(void *ctx,unsigned i){
 return ((const struct firmware_vm *)ctx)->aps[i].execution.state.host_dirty;
}
static bool invalidate(void *ctx,uint64_t root){
 assert(ctx==&firmware_vm&&root==firmware_vm.memory->eptp);
 return fmp_shared_invept();
}
static struct syle_execution_sync sync_state(void){
 return (struct syle_execution_sync){
  .ctx=&firmware_vm,.vm=&firmware_vm,.memory=firmware_vm.memory,.eptp=firmware_vm.memory->eptp,
  .armed_rip=lvn_armed_rip,.bsp_dirty=firmware_vm.bsp.state.host_dirty,
  .guest_aps=FW_CPU_COUNT-1,.host_aps=FMP_HOST_CPUS-1,
  .controller_ready=controller_ready,.host_ap_ready=host_ap_ready,.guest_ap_dirty=guest_ap_dirty,
  .invalidate=invalidate,
 };
}
static bool fmg_memory_quiescent(void *ctx,const struct firmware_memory *memory){
 const struct syle_execution_sync sync=sync_state();
 return syle_execution_quiescent(&sync,ctx,memory);
}
static bool fmg_memory_invalidate(void *ctx,const struct firmware_memory *memory,uint64_t root){
 const struct syle_execution_sync sync=sync_state();
 return syle_execution_invalidate(&sync,ctx,memory,root);
}
int main(void){
 firmware_vm.memory=&memory_backing;
 firmware_vm.memory->eptp=0x10001e;
 host_pool.bsp.ops.invept=bsp_invept;host_pool.bsp.host.cpu.active=true;
 for(unsigned i=0;i<2;i++){host_pool.aps[i].idle=true;host_pool.aps[i].session.host.cpu.active=true;}
 host_pool.selected=2; /* Exited AP selection is legal on the controller. */
 assert(fmg_memory_quiescent(&firmware_vm,firmware_vm.memory));
 assert(fmg_memory_invalidate(&firmware_vm,firmware_vm.memory,firmware_vm.memory->eptp));
 assert(bsp_flushes==1&&host_pool.aps[0].waited==1&&host_pool.aps[1].waited==1);
 host_pool.aps[0].idle=false;
 assert(!fmg_memory_invalidate(&firmware_vm,firmware_vm.memory,firmware_vm.memory->eptp)&&bsp_flushes==1);
 host_pool.aps[0].idle=true;host_pool.aps[0].fail=true;
 assert(!fmg_memory_invalidate(&firmware_vm,firmware_vm.memory,firmware_vm.memory->eptp));
 assert(host_pool.aps[0].waited==2&&host_pool.aps[1].waited==2); // Drain every submitted lane on failure.
 host_pool.aps[0].fail=false;
 assert(fmg_memory_invalidate(&firmware_vm,firmware_vm.memory,firmware_vm.memory->eptp));
 assert(host_pool.aps[0].waited==3&&host_pool.aps[1].waited==3);
 controller_id=1;assert(!fmg_memory_quiescent(&firmware_vm,firmware_vm.memory));controller_id=0;
 firmware_vm.aps[1].execution.state.host_dirty=true;
 assert(!fmg_memory_quiescent(&firmware_vm,firmware_vm.memory));
 firmware_vm.aps[1].execution.state.host_dirty=false;
 lvn_armed_rip=1;assert(!fmg_memory_quiescent(&firmware_vm,firmware_vm.memory));lvn_armed_rip=0;
 assert(!fmg_memory_invalidate(&firmware_vm,firmware_vm.memory,0x20001e));
 host_pool.bsp.host.cpu.active=false;host_pool.aps[1].session.host.cpu.active=false;
 unsigned before=bsp_flushes;
 assert(fmg_memory_invalidate(&firmware_vm,firmware_vm.memory,firmware_vm.memory->eptp));
 assert(bsp_flushes==before&&host_pool.aps[0].waited==4&&host_pool.aps[1].waited==3);
 /* A lane remains owed an acknowledgement even if its state changes after submit. */
 deactivate_on_submit=true;
 assert(fmg_memory_invalidate(&firmware_vm,firmware_vm.memory,firmware_vm.memory->eptp));
 assert(host_pool.aps[0].idle&&host_pool.aps[0].waited==5&&!host_pool.aps[0].session.host.cpu.active);
 puts("EPT execution sync: controller exclusion, all-CPU acknowledgements, failure drain and VMXOFF lanes PASS");
}
