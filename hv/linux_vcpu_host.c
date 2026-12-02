#include "linux_vcpu_host.h"
#include "arch/x86/vmx/host_state.h"
static bool canon(uint64_t v){uint64_t x=v>>47;return x==0||x==0x1ffff;}
static bool ops_ok(const struct lvh_ops*o,sg_allocate_role_fn allocate_role){return o&&o->intel_vmx&&o->physical_bits>=32&&o->physical_bits<=52&&o->capture&&o->read_msr&&o->vmxon&&o->vmclear&&o->vmptrld&&o->vmwrite&&o->invept&&o->vmxoff&&(allocate_role||o->memory.allocate)&&o->memory.release&&o->memory.map&&o->memory.writeback;}
static bool region(struct lvh_context*c,const struct linux_guest_memory*m,uint64_t*p,enum sg_memory_role role,sg_allocate_role_fn allocate_role){
 struct sg_memory_ops*o=&c->owner.memory;*p=allocate_role?allocate_role(o->context,role):o->allocate(o->context);
 /* Untrusted cross-owner overlap must be detected BEFORE WB/map/zero.
  * A broken allocator cannot authorize release of someone else's page. */
 uint64_t base=*p&~UINT64_C(4095);
 if(*p){
  bool alias=(p==&c->vmcs.page&&base==(c->cpu.page&~UINT64_C(4095)));
  for(unsigned i=0;i<LGM_PAGE_COUNT;i++)if(base==m->pages[i])alias=true;
  for(unsigned i=0;i<LGM_TABLE_COUNT;i++)if(base==m->tables[i])alias=true;
  if(alias){c->quarantined=true;return false;}
 }
 return vmx_region_initialize(*p,c->basic,c->caps.physical_bits,o);
}
static bool open_context(struct lvh_context*c,const struct lvh_ops*o,const struct linux_guest_memory*m,uint64_t rsp,uint64_t rip,sg_allocate_role_fn allocate_role){
 if(c)c->open_stage=1;
 if(!c||!ops_ok(o,allocate_role)||!m||c->quarantined||c->cpu.active||c->ready||c->cpu.page||c->vmcs.page||!rsp||!rip||(rsp&15)||!canon(rsp)||!canon(rip))return false;
 c->owner=*o;c->vmcs.eptp=m->eptp;c->vmcs.detached=false;
 c->open_stage=2;if(!vmx_host_read_caps(c))return false;
 c->open_stage=3;if(!vmx_host_capture(c))return false;
 c->open_stage=4;if(!lvp_prepare(m,&c->caps,&c->plan))return false;
 c->open_stage=5;
 if(!region(c,m,&c->cpu.page,SG_MEMORY_VMXON,allocate_role)||!region(c,m,&c->vmcs.page,SG_MEMORY_VMCS,allocate_role))goto fail;
 c->open_stage=6;
 if(!vmx_cpu_enable(&c->cpu,&c->owner))goto fail;
 c->open_stage=7;
 if(!vmx_vmcs_select(&c->cpu,&c->vmcs,&c->owner))goto fail;
 c->open_stage=8;
 if(!vmx_vmcs_program_guest(c))goto fail;
 c->open_stage=9;
 if(!vmx_host_program_return(c,rsp,rip))goto fail;
 c->ready=true;c->open_stage=10;return true;
fail:
 (void)lvh_close(c);return false;
}
bool lvh_open(struct lvh_context*c,const struct lvh_ops*o,const struct linux_guest_memory*m,uint64_t rsp,uint64_t rip){
 return open_context(c,o,m,rsp,rip,0);
}
bool lvh_open_roles(struct lvh_context*c,const struct lvh_ops*o,const struct linux_guest_memory*m,uint64_t rsp,uint64_t rip,sg_allocate_role_fn allocate_role){
 return allocate_role&&open_context(c,o,m,rsp,rip,allocate_role);
}
static bool rebind_vmcs(struct lvh_context*c,const struct linux_guest_memory*m,
                        uint64_t rsp,uint64_t rip,sg_allocate_role_fn allocate_role){
 if(!c||!ops_ok(&c->owner,allocate_role)||!m||c->quarantined||!c->cpu.active||
    !c->cpu.page||c->ready||c->vmcs.page||!c->vmcs.detached||
    !rsp||!rip||(rsp&15)||!canon(rsp)||!canon(rip))return false;
 /* The retained VMXON page must also be disjoint from the new Guest. */
 for(unsigned i=0;i<LGM_PAGE_COUNT;i++)if(c->cpu.page==m->pages[i]){c->quarantined=true;return false;}
 for(unsigned i=0;i<LGM_TABLE_COUNT;i++)if(c->cpu.page==m->tables[i]){c->quarantined=true;return false;}
 if(!vmx_host_capture(c)||!lvp_prepare(m,&c->caps,&c->plan))return false;
 c->vmcs.eptp=m->eptp;
 /* Keep detached while initialization may fail: this page has never been
  * selected, so release must not VMCLEAR an uninitialized control region. */
 if(!region(c,m,&c->vmcs.page,SG_MEMORY_VMCS,allocate_role))return false;
 c->vmcs.detached=false;
 if(!vmx_vmcs_select(&c->cpu,&c->vmcs,&c->owner)||
    !vmx_vmcs_program_guest(c)||!vmx_host_program_return(c,rsp,rip))return false;
 c->ready=true;
 return true;
}
bool lvh_rebind_vmcs(struct lvh_context*c,const struct linux_guest_memory*m,uint64_t rsp,uint64_t rip){
 return rebind_vmcs(c,m,rsp,rip,0);
}
bool lvh_rebind_vmcs_roles(struct lvh_context*c,const struct linux_guest_memory*m,uint64_t rsp,uint64_t rip,sg_allocate_role_fn allocate_role){
 return allocate_role&&rebind_vmcs(c,m,rsp,rip,allocate_role);
}
