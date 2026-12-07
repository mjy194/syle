#include "../../hvpp/vm/ap_instruction_route.h"
#include "../../hvpp/vm/vcpu/instructions.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../core/firmware_ap.h"
#include "../firmware_cpu_mode.h"
#include "../firmware_tsc_read.h"
static struct firmware_ap_cpu firmware_ap;
static struct {bool nested_enabled;struct {bool handoff;} smp;struct ftsc_state tsc;} firmware_vm;
static unsigned hit;static bool good=true;static uint64_t length=2;
uint32_t syle_hv_selected_lane(void){return 0;}
bool syle_hv_read_lane(uint32_t lane,uint32_t field,uint64_t *value){(void)lane;assert(field==0x0802||field==0x440c||field==0x6820);*value=field==0x440c?length:(field==0x0802?0x10:0x202);return good;}
bool syle_hv_write_lane(uint32_t lane,uint32_t field,uint64_t value){(void)lane;assert(field==0x681e&&value==0x1000+length);return good;}
uint8_t syle_hv_timer_shift(void){return 5;}
bool syle_firmware_ap_timer(unsigned shift,bool (*write)(uint32_t,uint64_t)){assert(shift==5&&write);hit=52;return good;}
bool firmware_ap_cpuid_query(void *ctx,uint32_t leaf,uint32_t sub,struct cpu_cpuid_result *out){(void)ctx;(void)leaf;(void)sub;hit=10;*out=(struct cpu_cpuid_result){1,2,3,4};return good;}
bool firmware_ap_mmio(void){hit=48;return good;}
#define SIMPLE(name,code) bool firmware_ap_##name##_exit(uint64_t len,uint64_t q){(void)len;(void)q;hit=code;return good;}
SIMPLE(cr,28) SIMPLE(cache,54) SIMPLE(debug,29)
bool firmware_ap_halt_exit(uint64_t len){(void)len;hit=12;return good;}
bool firmware_ap_pause_exit(uint64_t len){(void)len;hit=40;return good;}
#define REQUEST(name,code) bool firmware_ap_##name##_exit(const struct cpu_instruction *i){assert(i->length==length);hit=code;return good;}
REQUEST(pio,30) REQUEST(msr,31)
bool syle_vm_invlpg(const uint64_t *g,uint64_t rip,uint64_t q,unsigned len,bool scaled){(void)g;(void)rip;(void)q;(void)len;(void)scaled;hit=14;return good;}
bool firmware_ap_tsc_sample(void *ctx,uint64_t *value){(void)ctx;*value=1000;hit=16;return good;}
bool firmware_ap_route_nested_msr(uint32_t msr){return msr==0x10;}
bool firmware_ap_route_nested(const struct cpu_instruction *i){assert(i->length==length);hit=23;return good;}
bool firmware_ap_route_debug_pf(void){hit=100;return good;}
struct syle_ap_event_ops;
bool syle_ap_msr_gp(struct firmware_vcpu_execution *cpu,bool handoff,const struct syle_ap_event_ops *ops){assert(cpu==&firmware_ap.execution&&handoff&&ops);hit=55;return good;}
bool syle_ap_rdpmc_exit(struct firmware_ap_cpu *ap,uint64_t len,
                        bool (*read_field)(uint32_t,uint64_t *),
                        bool (*write_ctx)(void *,uint32_t,uint64_t),
                        void *gp_ctx,bool (*inject_gp)(void *)){
 assert(ap==&firmware_ap&&len==length&&read_field&&write_ctx&&gp_ctx&&inject_gp);hit=15;return good;
}
static bool firmware_ap_exit(const char **step){
 return syle_route_ap_instruction(&firmware_ap,firmware_vm.smp.handoff,firmware_vm.nested_enabled,false,
#ifdef SYLE_WINDOWS_GUEST
   true,
#else
   false,
#endif
   false,&firmware_vm.tsc,step);
}

int main(void){
 firmware_vm.smp.handoff=true;firmware_ap.execution.mode.ia32e=true;firmware_ap.last_rip=0x1000;
 const unsigned reasons[]={10,16,31,32,30,28,54,29,12,40,14,48,52};
 const char *step="dispatch.exit_handler";
 for(unsigned n=0;n<sizeof(reasons)/sizeof(reasons[0]);++n){
  firmware_ap.last_reason=reasons[n];hit=0;firmware_ap.execution.native.gpr[2]=0x999;
  assert(firmware_ap_exit(&step)&&hit==(reasons[n]==32?31:reasons[n]));
 }
 firmware_ap.last_reason=31;firmware_ap.execution.native.gpr[2]=0x10;hit=0;
 assert(firmware_ap_exit(&step)&&hit==16);
#ifdef SYLE_NESTED_VMX
 firmware_vm.nested_enabled=true;hit=0;
 assert(firmware_ap_exit(&step)&&hit==23);
 firmware_ap.last_reason=23;assert(firmware_ap_exit(&step));
 firmware_vm.nested_enabled=false;assert(!firmware_ap_exit(&step));
#endif
 firmware_ap.last_reason=0;hit=0;
 assert(syle_route_ap_instruction(&firmware_ap,false,false,true,false,false,&firmware_vm.tsc,&step)&&hit==100);
 firmware_ap.last_reason=15;hit=0;
#ifdef SYLE_WINDOWS_GUEST
 assert(firmware_ap_exit(&step)&&hit==15);
 firmware_ap.last_reason=55;length=3;hit=0;
 firmware_ap.execution.mode.cr4=FCM_OSXSAVE;
 firmware_ap.execution.native.gpr[2]=1;
 assert(firmware_ap_exit(&step)&&hit==55);
 firmware_ap.execution.native.gpr[2]=0;
 firmware_ap.execution.native.gpr[0]=3;
 firmware_ap.execution.native.gpr[3]=0;
 assert(firmware_ap_exit(&step)&&firmware_ap.execution.native.guest_xcr0==3);
 length=2;
#else
 assert(!firmware_ap_exit(&step)&&!hit&&!strcmp(step,"dispatch.unhandled_exit"));
#endif
 firmware_ap.last_reason=30;firmware_vm.smp.handoff=false;hit=0;
 assert(!firmware_ap_exit(&step)&&!hit&&!strcmp(step,"dispatch.unhandled_exit"));
 firmware_vm.smp.handoff=true;length=0;assert(!firmware_ap_exit(&step)&&!strcmp(step,"dispatch.invalid_length"));
 length=2;good=false;assert(!firmware_ap_exit(&step)&&!strcmp(step,"dispatch.read_length"));
 puts("AP instruction dispatch: actual production routing and nested/TSC/MSR precedence PASS");
}
