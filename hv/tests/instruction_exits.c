#include "../firmware_cpu_mode.h"
#include "../../hvpp/hv/nested_ops.h"
#include "../../hvpp/vm/vcpu/ext/pmu.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define SYLE_FIRMWARE_DISK
struct firmware_exit_frame {uint64_t rip,len,q,vector,cs,flags,blocking,pending_debug,user_ar,reason;};
static struct {
 struct {
  struct {bool failed;} debug_read;
  struct {uint64_t gpr[15];uint32_t guest_xcr0;struct guest_pmu pmu;bool pmu_available;} native;
  struct cpu_control_state mode;
 } bsp;
 struct syle_nested_ops nested_ops;
 bool nested_enabled;
} firmware_vm;
static unsigned debug_calls,invlpg_calls,tsc_calls,vmx_calls,gps,writes;
static bool effect_ok=true;
#ifdef SYLE_WINDOWS_GUEST
static bool write_ok=true;
#endif
static void log_text(const char *s){(void)s;}
static bool disk_debug(uint64_t rip,uint64_t q,unsigned len,uint64_t flags,uint64_t blocking,uint64_t pending,uint32_t vector){
 assert(rip==0x1000&&q==0x123&&len==3&&flags==0x302&&blocking==2&&pending==4&&vector==0);debug_calls++;return effect_ok;
}
static bool disk_invlpg(uint64_t rip,uint64_t q,unsigned len){assert(rip==0x1000&&q==0x123&&len==3);invlpg_calls++;return effect_ok;}
static bool firmware_tsc_exit(uint64_t reason,const struct firmware_exit_frame *f){assert(reason==16&&f->rip==0x1000);tsc_calls++;return effect_ok;}
#ifdef SYLE_NESTED_VMX
static enum syle_nested_status mock_nested_insn(void *ctx,uint32_t cpu_id,uint32_t reason,uint64_t rip,uint32_t len,uint64_t q,uint64_t flags){
 (void)ctx;(void)cpu_id;
 assert(reason==23&&rip==0x1000&&len==3&&q==0x123&&flags==0x202);vmx_calls++;
 return effect_ok?SYLE_NESTED_CONTINUE:SYLE_NESTED_FAULT;
}
#endif
#ifdef SYLE_WINDOWS_GUEST
static bool firmware_inject_gp(void *cpu,uint64_t flags){assert(cpu==&firmware_vm.bsp&&flags==0x202);gps++;return effect_ok;}
static bool wr(unsigned field,uint64_t value){assert(field==0x681e&&(value==0x1002||value==0x1003));writes++;return write_ok;}
static bool pic_write(void *ctx,uint32_t field,uint64_t value){(void)ctx;return wr(field,value);}
#endif
#include "instruction_exits.inc"
int main(void){
 struct firmware_exit_frame f={.rip=0x1000,.len=3,.q=0x123,.flags=0x302,.blocking=2,.pending_debug=4};
 assert(!firmware_exception_exit(&f)&&firmware_vm.bsp.debug_read.failed&&!writes);
 assert(firmware_dr_exit(&f)&&debug_calls==1);f.len=16;assert(!firmware_dr_exit(&f)&&debug_calls==1);f.len=3;
 assert(!firmware_invlpg_exit(&f)&&!invlpg_calls);f.flags=0x202;f.blocking=f.pending_debug=0;
 assert(firmware_invlpg_exit(&f)&&invlpg_calls==1);
 f.blocking=1;assert(firmware_rdtsc_exit(&f)&&tsc_calls==1);f.blocking=2;assert(!firmware_rdtsc_exit(&f)&&tsc_calls==1);f.blocking=0;
#ifdef SYLE_NESTED_VMX
 firmware_vm.nested_ops.handle_insn=mock_nested_insn;
#endif
 f.reason=23;assert(!firmware_vmx_exit(&f)&&!vmx_calls);firmware_vm.nested_enabled=true;
#ifdef SYLE_NESTED_VMX
 assert(firmware_vmx_exit(&f)&&vmx_calls==1);
 effect_ok=false;assert(!firmware_vmx_exit(&f)&&vmx_calls==2);effect_ok=true;
#else
 assert(!firmware_vmx_exit(&f)&&!vmx_calls);
#endif
#ifdef SYLE_WINDOWS_GUEST
 assert(!firmware_xsetbv_exit(&f)&&!writes&&!gps);
 firmware_vm.bsp.mode.cr4=FCM_OSXSAVE;firmware_vm.bsp.native.gpr[0]=3;
 assert(firmware_xsetbv_exit(&f)&&firmware_vm.bsp.native.guest_xcr0==3&&writes==1);
 firmware_vm.bsp.native.gpr[2]=1;assert(firmware_xsetbv_exit(&f)&&gps==1&&writes==1);
 effect_ok=false;assert(!firmware_xsetbv_exit(&f)&&gps==2&&writes==1);effect_ok=true;
 firmware_vm.bsp.native.gpr[2]=0;write_ok=false;assert(!firmware_xsetbv_exit(&f)&&writes==2);write_ok=true;
 f.len=2;firmware_vm.bsp.native.pmu_available=true;firmware_vm.bsp.native.pmu.counter[0]=0x100000002;
 assert(firmware_rdpmc_exit(&f)&&firmware_vm.bsp.native.gpr[0]==2&&firmware_vm.bsp.native.gpr[3]==1&&writes==3);
 firmware_vm.bsp.native.pmu_available=false;assert(firmware_rdpmc_exit(&f)&&gps==3&&writes==3);
 f.flags=0x302;assert(!firmware_rdpmc_exit(&f)&&gps==3&&writes==3);
#else
 assert(!firmware_xsetbv_exit(&f)&&!firmware_rdpmc_exit(&f)&&!writes&&!gps);
#endif
 puts("instruction exits: actual debug/INVLPG/TSC/VMX gates, XSETBV/RDPMC effects and failures PASS");
}
