#include "../../hvpp/vm/ap_instruction_route.h"
#include "../../hvpp/vm/vcpu/instructions.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
struct cpu_control_state {uint64_t cr4;bool ia32e;};
static struct {
 struct {struct {uint64_t gpr[15];uint32_t guest_xcr0;} native;struct cpu_control_state mode;} execution;
 uint64_t last_qual,last_reason,last_rip,tsc_sequence;
 struct {unsigned sequence;} win_tsc;
} firmware_ap;
static struct {bool nested_enabled;struct {bool handoff;} smp;int tsc;} firmware_vm;
static unsigned hit;static bool good=true;static uint64_t length=2;
static bool rd(unsigned field,uint64_t *value){assert(field==0x440c||field==0x6820);*value=field==0x440c?length:0x202;return good;}
static bool wr(unsigned field,uint64_t value){assert(field==0x681e&&value==0x1002);return good;}
static bool write_field(void *ctx,uint32_t field,uint64_t value){(void)ctx;return wr(field,value);}
static const struct cpu_instruction_io firmware_ap_instruction_io={0,0,write_field,0};
static struct cpu_instruction firmware_ap_instruction(uint64_t len){return (struct cpu_instruction){firmware_ap.execution.native.gpr,0x1000,len,0,firmware_ap.last_reason,0};}
static bool firmware_ap_cpuid_query(void *ctx,uint32_t leaf,uint32_t sub,struct cpu_cpuid_result *out){(void)ctx;(void)leaf;(void)sub;hit=10;*out=(struct cpu_cpuid_result){1,2,3,4};return good;}
static bool firmware_ap_timer_exit(void){hit=52;return good;}
static bool firmware_ap_mmio(void){hit=48;return good;}
#define SIMPLE(name,code) static bool firmware_ap_##name##_exit(uint64_t len,uint64_t q){(void)len;(void)q;hit=code;return good;}
SIMPLE(cr,28) SIMPLE(cache,54) SIMPLE(debug,29)
static bool firmware_ap_halt_exit(uint64_t len){(void)len;hit=12;return good;}
static bool firmware_ap_pause_exit(uint64_t len){(void)len;hit=40;return good;}
#define REQUEST(name,code) static bool firmware_ap_##name##_exit(const struct cpu_instruction *i){assert(i->length==length);hit=code;return good;}
REQUEST(pio,30) REQUEST(tsc,16) REQUEST(msr,31)
static bool disk_cpu_invlpg(const uint64_t *g,uint64_t rip,uint64_t q,unsigned len,bool scaled){(void)g;(void)rip;(void)q;(void)len;(void)scaled;hit=14;return good;}
static bool ftsc_handles(const int *state,uint64_t reason,uint32_t msr){(void)state;return reason==16||((reason==31||reason==32)&&msr==0x10);}
#ifdef SYLE_NESTED_VMX
static bool nested_msr_supported(uint32_t msr){return msr==0x10;}
REQUEST(nested,23)
#endif
#ifdef SYLE_WINDOWS_GUEST
#define FCM_OSXSAVE (1u<<18)
static bool fcm_xcr0_write(uint32_t *state,uint32_t index,uint64_t value){(void)state;(void)index;(void)value;return false;}
static bool firmware_ap_msr_gp(void){hit=55;return good;}
static bool firmware_ap_rdpmc_exit(uint64_t len){(void)len;hit=15;return good;}
#endif
static bool ap_tsc_handles(uint64_t reason,uint32_t msr){return ftsc_handles(&firmware_vm.tsc,reason,msr);}
#ifdef SYLE_DEBUG_L1_PF
static bool ap_debug_pf(void){return debug_pf_exit(firmware_vm.selected_ap,&firmware_ap.execution,firmware_ap.last_qual);}
#endif
static bool firmware_ap_exit(const char **step){
 const struct syle_ap_instruction_route ops={
  .gpr=firmware_ap.execution.native.gpr,.reason=firmware_ap.last_reason,.rip=firmware_ap.last_rip,
  .qualification=firmware_ap.last_qual,.cr4=firmware_ap.execution.mode.cr4,
  .handoff=firmware_vm.smp.handoff,.ia32e=firmware_ap.execution.mode.ia32e,
  .io=&firmware_ap_instruction_io,.instruction=firmware_ap_instruction,.read=rd,.write=wr,
  .timer=firmware_ap_timer_exit,.mmio=firmware_ap_mmio,.cr=firmware_ap_cr_exit,.cache=firmware_ap_cache_exit,
  .dr=firmware_ap_debug_exit,.halt=firmware_ap_halt_exit,.pause=firmware_ap_pause_exit,.pio=firmware_ap_pio_exit,
  .cpuid=firmware_ap_cpuid_query,.tsc_handles=ap_tsc_handles,.tsc=firmware_ap_tsc_exit,.msr=firmware_ap_msr_exit,
  .invlpg=disk_cpu_invlpg,
#ifdef SYLE_DEBUG_L1_PF
  .debug_pf=firmware_ap.execution.debug_pf.armed?ap_debug_pf:NULL,
#endif
#ifdef SYLE_NESTED_VMX
  .nested_enabled=firmware_vm.nested_enabled,.nested_msr=nested_msr_supported,.nested=firmware_ap_nested_exit,
#endif
#ifdef SYLE_WINDOWS_GUEST
  .scaled_tsc=firmware_ap.win_tsc.sequence!=0,.xcr0=&firmware_ap.execution.native.guest_xcr0,
  .rdpmc=firmware_ap_rdpmc_exit,.xcr0_write=fcm_xcr0_write,.gp=firmware_ap_msr_gp,
#elif defined(SYLE_RUNTIME_SMP)
  .scaled_tsc=firmware_ap.tsc_sequence!=0,
#endif
 };
 return syle_route_ap_instruction(&ops,step);
}

int main(void){
 firmware_vm.smp.handoff=true;firmware_ap.execution.mode.ia32e=true;firmware_ap.last_rip=0x1000;
 const unsigned reasons[]={10,16,31,32,30,28,54,29,12,40,14,48};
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
 firmware_ap.last_reason=30;firmware_vm.smp.handoff=false;hit=0;
 assert(!firmware_ap_exit(&step)&&!hit&&!strcmp(step,"dispatch.unhandled_exit"));
 firmware_vm.smp.handoff=true;length=0;assert(!firmware_ap_exit(&step)&&!strcmp(step,"dispatch.invalid_length"));
 length=2;good=false;assert(!firmware_ap_exit(&step)&&!strcmp(step,"dispatch.read_length"));
 puts("AP instruction dispatch: actual production routing and nested/TSC/MSR precedence PASS");
}
