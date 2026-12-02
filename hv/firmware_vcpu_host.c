#include "firmware_vcpu_host.h"
#include "arch/x86/vmx/host_state.h"
static bool canon(uint64_t v){uint64_t x=v>>47;return x==0||x==0x1ffff;}
static bool ops_ok(const struct lvh_ops*o){return o&&o->intel_vmx&&o->physical_bits>=32&&o->physical_bits<=52&&o->capture&&o->read_msr&&o->vmxon&&o->vmclear&&o->vmptrld&&o->vmwrite&&o->invept&&o->vmxoff&&o->memory.allocate&&o->memory.release&&o->memory.map&&o->memory.writeback;}
static bool region(struct lvh_context*c,const struct firmware_memory*m,uint64_t*p){
 struct sg_memory_ops*o=&c->owner.memory;*p=o->allocate(o->context);
 /* Untrusted cross-owner overlap must be detected BEFORE WB/map/zero.
  * A broken allocator cannot authorize release of someone else's page. */
 uint64_t base=*p&~UINT64_C(4095);
 if(*p){
  bool alias=(p==&c->vmcs.page&&base==(c->cpu.page&~UINT64_C(4095)));
  if(fwm_owned_page(m,base))alias=true;
  if(alias){c->quarantined=true;return false;}
 }
 return vmx_region_initialize(*p,c->basic,c->caps.physical_bits,o);
}
/* Program the currently selected VMCS with the shared address space and
 * the host return state captured on its owning physical CPU. */
bool fwh_program_reset(struct lvh_context*c,uint64_t rsp,uint64_t rip){
 return vmx_vmcs_program_guest(c)&&vmx_host_program_return(c,rsp,rip);
}
bool fwh_open(struct lvh_context*c,const struct lvh_ops*o,const struct firmware_memory*m,uint64_t rsp,uint64_t rip){
 if(c)c->open_stage=1;
 if(!c||!ops_ok(o)||!m||!m->prepared||c->quarantined||c->cpu.active||c->ready||c->cpu.page||c->vmcs.page||!rsp||!rip||(rsp&15)||!canon(rsp)||!canon(rip))return false;
 c->owner=*o;c->vmcs.eptp=m->eptp;c->vmcs.detached=false;
 c->open_stage=2;if(!vmx_host_read_caps(c))return false;
 c->open_stage=3;if(!vmx_host_capture(c))return false;
 c->open_stage=4;struct fwl_request request={m->layout.ram.size,m->layout.code.size,m->layout.vars.size,c->caps.physical_bits};
 c->open_stage=4;if(!fvp_reset_plan(&request,m->eptp,&c->caps,&c->plan))return false;
 c->open_stage=5;
 if(!region(c,m,&c->cpu.page)||!region(c,m,&c->vmcs.page))goto fail;
 c->open_stage=6;
 if(!vmx_cpu_enable(&c->cpu,&c->owner))goto fail;
 c->open_stage=7;
 if(!vmx_vmcs_select(&c->cpu,&c->vmcs,&c->owner))goto fail;
 c->open_stage=8;
 if(!fwh_program_reset(c,rsp,rip))goto fail;
 c->ready=true;c->open_stage=10;return true;
fail:
 (void)lvh_close(c);return false;
}
bool fwh_rebind_vmcs(struct lvh_context*c,const struct firmware_memory*m,uint64_t rsp,uint64_t rip){
 if(!c||!ops_ok(&c->owner)||!m||!m->prepared||c->quarantined||!c->cpu.active||
    !c->cpu.page||c->ready||c->vmcs.page||!c->vmcs.detached||
    !rsp||!rip||(rsp&15)||!canon(rsp)||!canon(rip))return false;
 if(fwm_owned_page(m,c->cpu.page)){c->quarantined=true;return false;}
 if(!vmx_host_capture(c))return false;
 struct fwl_request request={m->layout.ram.size,m->layout.code.size,m->layout.vars.size,c->caps.physical_bits};
 if(!fvp_reset_plan(&request,m->eptp,&c->caps,&c->plan))return false;
 c->vmcs.eptp=m->eptp;
 /* No hardware selection until the new page has been initialized. */
 if(!region(c,m,&c->vmcs.page))return false;
 c->vmcs.detached=false;
 if(!vmx_vmcs_select(&c->cpu,&c->vmcs,&c->owner)||!fwh_program_reset(c,rsp,rip))return false;
 c->ready=true;
 return true;
}
