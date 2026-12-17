#include "vmx_nested_glue.h"
#include "vmx_nested_context.h"
#include <hv/hvcpu.hpp>
#include "../../../support/diag.hpp"
#include "vmx_nested_runtime.h"
#include "nested_vmx.h"
#include "vmx_nested_types.h"
#include "../hw/field_plan.h"
extern "C" {
#include "../../../../include/syle/host_log.h"
}

namespace {
[[noreturn]] void glue_fatal(const vmx_nested_glue *g){
 g->io->fatal();
 __builtin_trap();
}

static syle::hvcpu *nested_hvcpu(const vmx_nested_glue *g,const nested_l1_context *ctx){
 if(!g||!g->hv_cpus||!g->cpus||!ctx||ctx<g->cpus)return nullptr;
 const auto idx=static_cast<unsigned>(ctx-g->cpus);
 if(idx>=g->cpu_count)return nullptr;
 return static_cast<syle::hvcpu *>(g->hv_cpus[idx]);
}

static void nested_drop_cpu(const vmx_nested_glue *g){
 struct nested_l1_context *ctx=(*g->current);
 if(auto *hc=nested_hvcpu(g,ctx))(void)hc->drain_nested_l2();
 if(ctx->cpu.page&&(!g->io->clear_vmcs(ctx->cpu.page)||
    !g->io->release_page(0,ctx->cpu.page)))glue_fatal(g);
 ctx->cpu={};
 ctx->composed_budget.vmcs=0;
}
struct shadow_ctx {
 const vmx_nested_glue *g;
 nested_l1_context *cpu;
};
static uint64_t shadow_alloc_cb(void *c){return static_cast<const shadow_ctx *>(c)->g->io->alloc_page(nullptr);}
static bool shadow_forbid_cb(void *c,uint64_t p,uint64_t vmcs_page){
 const auto *g=static_cast<const shadow_ctx *>(c)->g;
 return p==vmcs_page||p==g->vmxon_page||p==g->host_vmcs||g->io->owns_page(p);
}
static uint64_t *shadow_map_cb(void *c,uint64_t hpa){
 return static_cast<uint64_t *>(static_cast<const shadow_ctx *>(c)->g->io->map_page(nullptr,hpa));
}
static bool shadow_wb_cb(void *c,uint64_t hpa){return static_cast<const shadow_ctx *>(c)->g->io->writeback_page(nullptr,hpa);}
static bool shadow_release_cb(void *c,uint64_t hpa){return static_cast<const shadow_ctx *>(c)->g->io->release_page(nullptr,hpa);}
static bool shadow_flush_cb(void *c,uint64_t eptp){
 const auto *s=static_cast<const shadow_ctx *>(c);
 return s->g->io->sparse.flush(&s->cpu->composed_budget,eptp);
}
static bool shadow_ram_cb(void *c,uint64_t gpa,uint8_t access,uint64_t *hpa,const uint64_t **view,uint8_t *perms){
 return static_cast<const shadow_ctx *>(c)->g->io->ram_page(nullptr,gpa,access,hpa,view,perms);
}
static void shadow_fatal_cb(void *c){glue_fatal(static_cast<const shadow_ctx *>(c)->g);}
static vmx_nested_shadow_ept_io make_shadow_io(shadow_ctx *s){
 vmx_nested_shadow_ept_io io{};
 io.ctx=s;io.vmcs_page=s->cpu?s->cpu->cpu.page:0;
 io.alloc_page=shadow_alloc_cb;io.is_forbidden_page=shadow_forbid_cb;
 io.map_page=shadow_map_cb;io.wb_page=shadow_wb_cb;io.release_page=shadow_release_cb;
 io.flush_ept=shadow_flush_cb;io.ram_page=shadow_ram_cb;io.fatal_abort=shadow_fatal_cb;
 return io;
}
static void publish_shadow(nested_l1_context *ctx,const vmx_nested_win_ept_state &st){
 ctx->win_ept.root_hpa=st.root_hpa;ctx->win_ept.eptp=st.eptp;ctx->win_ept.pages=st.pages;
}
static bool nested_win_ept_init(const vmx_nested_glue *g,nested_l1_context *ctx){
 vmx_nested_win_ept_state st{ctx->win_ept.root_hpa,ctx->win_ept.eptp,ctx->win_ept.pages};
 shadow_ctx s{g,ctx};
 const auto io=make_shadow_io(&s);
 const bool ok=vmx_nested_win_ept_init(&st,&io);
 publish_shadow(ctx,st);
 return ok;
}
static bool nested_win_ept_fill_2m(const vmx_nested_glue *g,nested_l1_context *ctx,uint64_t base,
                                   const nested_ept_result *r){
 vmx_nested_win_ept_state st{ctx->win_ept.root_hpa,ctx->win_ept.eptp,ctx->win_ept.pages};
 shadow_ctx s{g,ctx};
 const auto io=make_shadow_io(&s);
 const bool ok=vmx_nested_win_ept_fill_2m(&st,&io,ctx->entry.eptp12,ctx->vmcs.physical_bits,base,r);
 publish_shadow(ctx,st);
 return ok;
}
static void nested_drop_ept(const vmx_nested_glue *g){
 auto *ctx=*g->current;
 if(g->shadow_large){
  if(ctx->win_ept.root_hpa){
   vmx_nested_win_ept_state st{ctx->win_ept.root_hpa,ctx->win_ept.eptp,ctx->win_ept.pages};
   shadow_ctx s{g,ctx};
   const auto io=make_shadow_io(&s);
   vmx_nested_win_ept_drop(&st,&io);
   publish_shadow(ctx,st);
  }
 }else{
  if(ctx->composed.root&&!nested_ept_sparse_destroy(&ctx->composed))glue_fatal(g);
  if(ctx->composed_budget.pages)glue_fatal(g);
 }
 ctx->composed_source=0;
}

static void cr_mismatch_cb(void *,uint64_t cr0,uint64_t cr3,uint64_t cr4,
                           uint64_t cur0,uint64_t cur3,uint64_t cur4){
 syle::diag::direct();
 log_text("NESTED.host_cr_mismatch cr0=");log_hex(cr0);log_text(" cr3=");log_hex(cr3);
 log_text(" cr4=");log_hex(cr4);log_text(" current_cr0=");log_hex(cur0);
 log_text(" current_cr3=");log_hex(cur3);log_text(" current_cr4=");log_hex(cur4);
 log_text("\n");
}
static uint64_t *plan_slot(const shadow_ctx *s,uint32_t field){
 for(unsigned i=0;i<s->g->plan->count;++i)
  if(s->g->plan->fields[i].encoding==field)return &s->cpu->cpu.fields[i];
 return nullptr;
}
static bool irq_win_read_cb(void *c,uint32_t field,uint64_t *out){
 auto *slot=plan_slot(static_cast<const shadow_ctx *>(c),field);
 if(!slot)return false;
 *out=*slot;return true;
}
static bool irq_win_write_cb(void *c,uint32_t field,uint64_t value){
 const auto *s=static_cast<const shadow_ctx *>(c);
 auto *slot=plan_slot(s,field);
 if(!slot||!s->g->io->wr(field,value))return false;
 *slot=value;return true;
}
static bool nested_sync_irq_window_direct(const vmx_nested_glue *g,nested_l1_context *ctx,
                                          uint64_t vmcs12_primary,bool want){
 shadow_ctx s{g,ctx};
 vmx_nested_vmcs_io io{};
 io.ctx=&s;io.vmcs_read=irq_win_read_cb;io.vmcs_write=irq_win_write_cb;
 return vmx_nested_sync_irq_window(ctx,&io,vmcs12_primary,want);
}

static bool rd_cb(void *c,uint32_t f,uint64_t *v){return static_cast<const vmx_nested_glue *>(c)->io->rd(f,v);}
static bool wr_cb(void *c,uint32_t f,uint64_t v){return static_cast<const vmx_nested_glue *>(c)->io->wr(f,v);}
static bool batch_cb(void *c,nested_vmcs_batch *b,bool w){return static_cast<const vmx_nested_glue *>(c)->io->batch(b,w);}
static vmx_nested_vmcs_io vmcs_io(vmx_nested_glue const *g,nested_l1_context *ctx){
 vmx_nested_vmcs_io io{};
 io.ctx=const_cast<vmx_nested_glue *>(g);
 io.vmcs_read=rd_cb;io.vmcs_write=wr_cb;io.batch_exec=batch_cb;io.on_cr_mismatch=cr_mismatch_cb;
 if(g->switched_pmu){
  io.windows_profile=true;
  io.switchable_cr4=ctx->l1_native->extra_cr4;
  io.pmu_global_out=&ctx->l1_native->pmu.global;
 }
 return io;
}
static bool nested_reflect_host(const vmx_nested_glue *g){
 auto *ctx=*g->current;
 const auto io=vmcs_io(g,ctx);
 return vmx_nested_reflect_host(ctx,&io);
}
static bool nested_save_exit(const vmx_nested_glue *g){
 auto *ctx=*g->current;
 const auto io=vmcs_io(g,ctx);
 uint32_t encodings[LVP_MAX_FIELDS];
 const unsigned count=g->plan->count;
 if(count>LVP_MAX_FIELDS)return false;
 for(unsigned i=0;i<count;++i)encodings[i]=g->plan->fields[i].encoding;
 return vmx_nested_save_exit(ctx,&io,encodings,count);
}
static bool nested_reentry_event(const vmx_nested_glue *g,nested_l1_context *ctx){
 const auto io=vmcs_io(g,ctx);
 return vmx_nested_reentry_event(ctx,&io);
}
static bool nested_rdtsc(const vmx_nested_glue *g){
 auto *ctx=*g->current;
 vmx_nested_rdtsc_io io{const_cast<vmx_nested_glue *>(g),rd_cb,wr_cb,g->io->rdtsc_sample};
 vmx_nested_rdtsc_result res{};
 if(!vmx_nested_emulate_rdtsc(&ctx->vmcs,g->tsc_origin,ctx->l1_native->gpr,&io,&res))return false;
 if(g->io->clock_trace)g->io->clock_trace(ctx,&res);
 return true;
}
static bool nested_preempt_ticks(const vmx_nested_glue *g,const nested_l1_context *ctx,uint64_t *ticks){
 bool enabled=false;
 uint64_t deadline=0;
#ifdef SYLE_NESTED_VMX_TIMER
 enabled=g->virtual_timer&&ctx->entry.timer_enabled;
 deadline=ctx->entry.timer_deadline;
#else
 (void)ctx;
#endif
 return vmx_nested_preempt_ticks(g->shadow_large,enabled,deadline,g->timer_shift,nullptr,g->io->clock_sample,ticks);
}
#ifdef SYLE_L2_TSC_SCALING
#define L2_TSC_OFFSET (1u<<3)
#define L2_RDTSC_EXIT (1u<<12)
#define L2_TSC_SCALE (1u<<25)

/* VMCS12 TSC offset stays in 10 MHz units. Only VMCS02 gets the hardware
 * transform. A new or invalid reference epoch falls back to trapped reads. */
static uint32_t nested_tsc_sequence(const vmx_nested_glue *g,struct nested_l1_context *ctx,uint64_t *offset,uint64_t *multiplier){
 uint64_t vmx_offset;
 const uint32_t sequence=g->io->tsc_parameters(multiplier,&vmx_offset);
 return vmx_nested_compute_tsc_sequence(&ctx->vmcs,sequence,g->io->sequence_valid(sequence),
                                        *multiplier,vmx_offset,g->tsc_origin,
                                        g->primary_caps,g->secondary_caps,offset);
}

static bool nested_tsc_batch_add_cb(void *c,uint32_t field,uint64_t value){
 return vmx_nested_batch_add((struct nested_vmcs_batch*)c,field,value);
}

static bool nested_tsc_revalidate(const vmx_nested_glue *g,struct nested_l1_context *ctx){
 if(!ctx->entry.tsc_sequence||g->io->sequence_valid(ctx->entry.tsc_sequence))return true;
 struct nested_vmcs_batch batch{};
 uint32_t plan_fields[SYLE_VMX_NESTED_MAX_FIELDS];
 uint64_t staged_fields[SYLE_VMX_NESTED_MAX_FIELDS];
 uint32_t staged_sequence=ctx->entry.tsc_sequence;
 const unsigned count=g->plan->count;
 if(count>SYLE_VMX_NESTED_MAX_FIELDS)return false;
 for(unsigned i=0;i<count;i++){
  plan_fields[i]=g->plan->fields[i].encoding;
  staged_fields[i]=ctx->cpu.fields[i];
 }
 if(!vmx_nested_revalidate_tsc_scaling(&staged_sequence,false,plan_fields,count,
                                       staged_fields,&batch,nested_tsc_batch_add_cb)||
    !g->io->batch(&batch,true))return false;
 for(unsigned i=0;i<count;i++)ctx->cpu.fields[i]=staged_fields[i];
 ctx->entry.tsc_sequence=staged_sequence;
 return true;
}
#endif

static int nested_cache_intercept(struct nested_l1_context *ctx){
 uint64_t primary=0;
 bool ok=ctx->entry.reason==54?nvmx_peek(&ctx->vmcs,0x4002,&primary):true;
 return vmx_nested_cache_intercept(ctx->entry.reason,ctx->entry.sec,ok,primary);
}

static bool nested_execute_slice(const vmx_nested_glue *g);
static bool nested_run_entry(const vmx_nested_glue *g){
 if(!g->io->can_enter()||g->plan->count>LVP_MAX_FIELDS)return false;
 struct nested_l1_context *ctx=(*g->current);
 if(ctx->cache.failed||ctx->cache.busy){ctx->cache.failed=true;return false;}
 ctx->entry={};
 if(!nvmx_peek(&ctx->vmcs,0x6800,&ctx->entry.guest_cr0)||
    !nvmx_peek(&ctx->vmcs,0x6802,&ctx->entry.guest_cr3)||
    !nvmx_peek(&ctx->vmcs,0x6804,&ctx->entry.guest_cr4)||
    !nvmx_peek(&ctx->vmcs,0x201a,&ctx->entry.eptp12)||
    !nvmx_peek(&ctx->vmcs,0x4014,&ctx->entry.entry_count)||
    !nvmx_peek(&ctx->vmcs,0x4010,&ctx->entry.exit_count)||
    !nvmx_peek(&ctx->vmcs,0x400e,&ctx->entry.store_count))return false;
 uint64_t en,secondary,event,flags,rip,link;
 if(!nvmx_peek(&ctx->vmcs,0x4012,&en)||!nvmx_peek(&ctx->vmcs,0x401e,&secondary)||
    !nvmx_peek(&ctx->vmcs,0x4016,&event)||!nvmx_peek(&ctx->vmcs,0x6820,&flags)||
    !nvmx_peek(&ctx->vmcs,0x681e,&rip)||!nvmx_peek(&ctx->vmcs,0x2800,&link))return false;
 ctx->entry.en=en;ctx->entry.sec=secondary;ctx->entry.event=event;ctx->entry.rip=rip;ctx->entry.link=link;
 ctx->entry.stage=1;
 if((event&0x800007ffu)==0x80000030u){
  ctx->irq0_cost.pending=true;ctx->irq0_cost.eoi=false;
  ctx->irq0_cost.begin=(*g->reference);ctx->irq0_cost.ops_begin=ctx->irq0_cost.vmx_ops;
 }
 /* The virtual controls omit LOAD_EFER. For IA-32e entry, inherit
  * L1's guest EFER and set LME/LMA in the L0-owned VMCS02. */
 const uint64_t extra_cr4=g->switched_pmu?ctx->l1_native->extra_cr4:0;
 const uint32_t ia32e_entry=1u<<9;
 bool long_mode=(en&ia32e_entry)!=0;
 bool unrestricted=false;
 unrestricted=g->smp&&(secondary&128)&&(g->secondary_caps&(UINT64_C(1)<<39));
 uint64_t cs_ar,dr7,debugctl;
 if(!nvmx_peek(&ctx->vmcs,0x4816,&cs_ar)||!nvmx_peek(&ctx->vmcs,0x681a,&dr7)||
    !nvmx_peek(&ctx->vmcs,0x2802,&debugctl))return false;
 if(debugctl||(dr7&~UINT64_C(0x400))){
  log_text("NESTED.entry_debug dr7=");log_hex(dr7);log_text(" debugctl=");log_hex(debugctl);log_text("\n");return false;
 }
 if(long_mode){
  uint64_t code=cs_ar&0x16098;
  /* IA-32e is enabled before the AP's far jump to a 64-bit CS, and 64-bit
   * OSes also run 32-bit compatibility-mode user segments. */
  bool compatibility=(code==0x4098||(unrestricted&&code==0x98))&&rip<=UINT32_MAX;
  if((code!=0x2098&&!compatibility)||(flags&(1u<<17)))return false;
 }
 /* Long-mode fetches remain constrained by guest paging and EPT02. */
 if(long_mode){
  if(((rip>>47)!=0&&(rip>>47)!=0x1ffff)||
     (ctx->entry.guest_cr0&~UINT64_C(0x5000e))!=0x80000031||
     (ctx->entry.guest_cr4&~(UINT64_C(0x6d8)|g->extra_cr4_mask|extra_cr4))!=0x2020)return false;
 }else if(unrestricted){
  /* An AP enters at its SIPI vector and may run 16-bit or protected-mode
   * trampoline code before switching to IA-32e. EPT02 still owns every
   * instruction fetch and guest page-table walk. */
  if(rip>UINT32_MAX||(ctx->entry.guest_cr0&~UINT64_C(0xe005003f))||
     (ctx->entry.guest_cr4&~(UINT64_C(0x26f8)|g->extra_cr4_mask|extra_cr4))||!(ctx->entry.guest_cr4&0x2000))return false;
 }else if(rip>=4096||ctx->entry.guest_cr0!=0x80000031||ctx->entry.guest_cr4!=0x2011)return false;
 uint32_t entry_allowed=4u|ia32e_entry;
 if(g->virtual_vpid)secondary&=~UINT64_C(32); /* VMCS12 VPID is virtual. */
 if(g->switched_pmu&&ctx->l1_native->pmu_available)entry_allowed|=1u<<13;
 if((en&~entry_allowed)||secondary!=(unrestricted?130u:2u)||!vmx_nested_event_valid(event)||link!=UINT64_MAX||
    (ctx->entry.guest_cr3&4095)||(ctx->entry.guest_cr3>>ctx->vmcs.physical_bits)||
    (ctx->entry.eptp12&4095)!=0x1e||(ctx->entry.eptp12>>ctx->vmcs.physical_bits)||
    ctx->entry.entry_count||ctx->entry.exit_count||ctx->entry.store_count)return false;
 static const uint32_t host_fields[]={
  0xc00,0xc02,0xc04,0xc06,0xc08,0xc0a,0xc0c,0x4c00,0x2c00,0x2c02,
  0x6c00,0x6c02,0x6c04,0x6c06,0x6c08,0x6c0a,0x6c0c,0x6c0e,0x6c10,0x6c12,0x6c14,0x6c16};
 uint64_t inherited_pat=0;
 if(g->io->pat_valid&&(!g->io->rd(0x2804,&inherited_pat)||!g->io->pat_valid(inherited_pat)))return false;
 uint64_t host_values[sizeof host_fields/sizeof *host_fields];
 bool fresh=!ctx->cpu.page,loaded=false;
 nested_vmcs_batch batch{};
#ifdef SYLE_L2_TSC_SCALING
 uint64_t tsc_offset=0,multiplier=0;
#endif
 ctx->entry.stage=2;
 if(ctx->composed_source!=ctx->entry.eptp12)nested_drop_ept(g);
 if(fresh){
  for(unsigned i=0;i<sizeof host_fields/sizeof *host_fields;i++)
   if(!g->io->rd(host_fields[i],&host_values[i]))return false;
  uint64_t page=g->io->alloc_page(0);
  if(!page)return false;
  if(page==g->host_vmcs||page==g->vmxon_page||g->io->owns_page(page))glue_fatal(g);
  auto *region=static_cast<uint32_t *>(g->io->map_page(nullptr,page));
  if(!region||!g->io->writeback_page(0,page)){if(!g->io->release_page(0,page))glue_fatal(g);return false;}
  for(unsigned i=0;i<1024;i++)region[i]=0;
  region[0]=g->vmx_basic&0x7fffffff;
  if(!g->io->clear_vmcs(page))glue_fatal(g);
  ctx->cpu.page=ctx->composed_budget.vmcs=page;
 }
 if(g->shadow_large){
  if(!ctx->win_ept.root_hpa&&!nested_win_ept_init(g,ctx))goto done;
 }else if(!ctx->composed.root){
  if(!nested_ept_sparse_init(&ctx->composed,&g->io->sparse,&ctx->composed_budget,g->physical_bits))goto done;
 }
 ctx->composed_source=ctx->entry.eptp12;
 if(!g->io->switch_vmcs(*ctx->l1_page,ctx->cpu.page))goto done;
 loaded=true;ctx->entry.stage=3;
 if(fresh){
  for(unsigned i=0;i<sizeof host_fields/sizeof *host_fields;i++)
   if(!g->io->wr(host_fields[i],host_values[i]))goto done;
  uint64_t mg=0,mh=0;
  syle::hvcpu *hc=nested_hvcpu(g,ctx);
  if(!(hc&&hc->bound_pcpu()>=0&&hc->on_bound_pcpu())&&
     g->io->msr_list&&g->io->msr_list((unsigned)(ctx-g->cpus),&mg,&mh)){
   if(!g->io->wr(0x2006,mg)||!g->io->wr(0x2008,mh)||!g->io->wr(0x200a,mg))goto done;
  }
 }
#ifdef SYLE_L2_TSC_SCALING
 if(long_mode&&g->io->tsc_parameters)ctx->entry.tsc_sequence=nested_tsc_sequence(g,ctx,&tsc_offset,&multiplier);
 if(ctx->entry.tsc_sequence&&ctx->cpu.tsc_multiplier!=multiplier){
  if(!vmx_nested_batch_add(&batch,0x2032,multiplier))goto done;
  ctx->cpu.tsc_multiplier=multiplier;
 }
#endif
 for(unsigned i=0;i<g->plan->count;i++){
  uint32_t f=g->plan->fields[i].encoding;
  ctx->entry.field=f;
  uint64_t v=g->plan->fields[i].value;
  if(g->virtual_vpid&&f==0x401e)v&=~UINT64_C(32); /* flush L2 translations at VM transitions */
  /* Guest-state fields only. Physical controls always come from the L0 plan. */
  if(((f>>10)&3)==2 && f!=0x482e && f!=0x2804 && f!=0x2806){
   if(!nvmx_peek(&ctx->vmcs,f,&v))goto done;
   if(f==0x6804)v|=0x2000;
  }
  /* Page-table roots resolve through EPT02. Honor KVM's CR3, INVLPG,
   * interrupt-window and PAUSE controls; retain L0's other intercepts. */
  if((long_mode||unrestricted)&&f==0x4002){
   uint64_t primary;
   if(!nvmx_peek(&ctx->vmcs,f,&primary))goto done;
   const uint32_t selective_exits=(1u<<2)|(1u<<9)|(1u<<15)|(1u<<16)|(1u<<30);
   v=(v&~selective_exits)|(primary&selective_exits);
   if(g->yield_on_pause&&g->cpu_count>2&&ctx!=g->cpus&&long_mode&&
      (g->primary_caps&(UINT64_C(1)<<62)))v|=1u<<30;
  }
  if((long_mode||unrestricted)&&(f==0x6000||f==0x6002||f==0x6004||f==0x6006))
   if(!nvmx_peek(&ctx->vmcs,f,&v))goto done;
  if(g->io->pat_valid&&f==0x2804)v=inherited_pat;
  if(long_mode&&f==0x4012)v|=ia32e_entry;
  if(long_mode&&f==0x2806)v=ctx->l1_mode->efer|0x500;
  if(f==0x4016)v=(event&(1u<<31))?event:0;
  if(f==0x401a&&vmx_nested_event_has_len(event)&&
     (!nvmx_peek(&ctx->vmcs,f,&v)||!v||v>15))goto done;
  if(f==0x4018&&(event&(1u<<11))&&!nvmx_peek(&ctx->vmcs,f,&v))goto done;
  if(f==0x201a)v=g->shadow_large?ctx->win_ept.eptp:ctx->composed.eptp;
#ifdef SYLE_L2_TSC_SCALING
  if(ctx->entry.tsc_sequence){
   if(f==0x4002)v=(v&~L2_RDTSC_EXIT)|L2_TSC_OFFSET;
   if(f==0x401e)v|=L2_TSC_SCALE;
   if(f==0x2010)v=tsc_offset;
  }
#endif
  if(f==0x4004)v=UINT32_MAX;
  if(long_mode&&(f==0x4004||f==0x4006||f==0x4008))
   if(!nvmx_peek(&ctx->vmcs,f,&v))goto done;
  if(g->io->msr_list&&(f==0x400e||f==0x4010||f==0x4014)){
   uint64_t mg=0,mh=0;
   syle::hvcpu *hc=nested_hvcpu(g,ctx);
   if(!(hc&&hc->bound_pcpu()>=0&&hc->on_bound_pcpu())&&
      g->io->msr_list((unsigned)(ctx-g->cpus),&mg,&mh))v=LVS_MSR_COUNT;
  }
  /* Event delivery, the timer and hardware-saved MSRs may have changed
   * outside the reflected VMCS12 state. Always refresh those fields. */
  if(fresh||ctx->cpu.fields[i]!=v||f==0x482e||f==0x2804||f==0x2806||
     f==0x4016||f==0x4018||f==0x401a){
   if(!vmx_nested_batch_add(&batch,f,v))goto done;
   ctx->cpu.fields[i]=v;
  }
 }
 if(!g->io->batch(&batch,true))goto done;
 ctx->entry.stage=4;
 ctx->entry.long_mode=long_mode;
 ctx->entry.unrestricted=unrestricted;
#ifdef SYLE_NESTED_VMX_TIMER
 if(g->virtual_timer){
  uint64_t pin,exit;
  if(!nvmx_peek(&ctx->vmcs,0x4000,&pin)||!nvmx_peek(&ctx->vmcs,0x400c,&exit)||
     (exit&(1u<<22)))goto done; /* VM-exit timer save is not advertised. */
  if(pin&(1u<<6)){
   uint64_t count,tsc;
   if(!nvmx_peek(&ctx->vmcs,0x482e,&count)||!g->io->clock_sample(nullptr,&tsc)||
      tsc>UINT64_MAX-(count<<SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT))goto done;
   ctx->entry.timer_deadline=tsc+(count<<SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT);
   ctx->entry.timer_enabled=true;
  }
 }
#endif
#ifdef SYLE_TRACE_L2_CLOCK
 if((event&0x800007ffu)==0x800000ecu){
  ctx->entry.trace_timer_pending=true;
  if(g->io->timer_trace)g->io->timer_trace(ctx,VMX_GLUE_TIMER_SUBMIT);
 }
#endif
 if(g->switched_pmu&&(en&(1u<<13))){
  uint64_t guest;
  if(!nvmx_peek(&ctx->vmcs,0x2808,&guest)||!gpm_valid_global(guest))goto done;
  ctx->l1_native->pmu.global=(uint32_t)guest;
 }
 if(g->io->debug_entry)g->io->debug_entry(ctx);
 return nested_execute_slice(g);
done:
 if(loaded&&!g->io->switch_vmcs(ctx->cpu.page,*ctx->l1_page))glue_fatal(g);
 nested_drop_cpu(g);
 nested_drop_ept(g);
 return false;
}

struct cache_binding {const vmx_nested_glue *g; nested_l1_context *cpu;};
static bool cache_barrier(void *c){return static_cast<cache_binding *>(c)->g->io->ordering_barrier();}
static bool cache_maintain(void *c,bool *attempted){return static_cast<cache_binding *>(c)->g->io->cache_maintain(attempted);}
static bool cache_write(void *c,uint32_t f,uint64_t v){return static_cast<cache_binding *>(c)->g->io->wr(f,v);}
static bool cache_reentry(void *c){
 auto *binding=static_cast<cache_binding *>(c);
 return nested_reentry_event(binding->g,binding->cpu);
}
static bool nested_cache_complete(const vmx_nested_glue *g,nested_l1_context *ctx,uint64_t next,
                                  uint64_t flags,uint64_t blocking,bool ordering_only){
 cache_binding binding{g,ctx};
 const vmx_nested_cache_io io{&binding,cache_barrier,cache_maintain,cache_write,cache_reentry};
 return vmx_nested_cache_complete(&ctx->cache.failed,&ctx->cache.busy,next,flags,blocking,
                                  g->ordering_cache&&ordering_only,&io);
}
static bool nested_execute_slice(const vmx_nested_glue *g){
 struct nested_l1_context *ctx=(*g->current);
 bool long_mode=ctx->entry.long_mode,unrestricted=ctx->entry.unrestricted,reflect=false;
 ctx->entry.suspended=false;
 uint32_t previous_resume=ctx->l1_native->resume;
 unsigned attempt=0,limit=long_mode?32768u:32u;
 if(g->smp&&limit>256)limit=256;
 for(;attempt<limit;attempt++){
  ctx->entry.attempt=attempt;
  enum lvs_result outcome;
  bool was_prefetched=false;
#if defined(SYLE_HOST_PARALLEL) || defined(SYLE_HOST_SMP)
  if(ctx->entry.prefetched){
   outcome=ctx->entry.outcome;
   ctx->entry.prefetched=false;
   was_prefetched=true;
  }else
#endif
  {
   if(long_mode&&g->io->irq_active&&g->io->irq_active()){
    uint64_t pin,primary,rflags,block,entry_event;
    bool want_window=false;
    if(!nvmx_peek(&ctx->vmcs,0x4000,&pin)||!nvmx_peek(&ctx->vmcs,0x4002,&primary)||
       !g->io->rd(0x6820,&rflags)||!g->io->rd(0x4824,&block)||!g->io->rd(0x4016,&entry_event))break;
    int irq_state=g->io->l2_interrupt(ctx-g->cpus,(uint32_t)pin,block,
                                          rflags,&entry_event,&ctx->entry.halted,&want_window);
    if(irq_state<0)break;
    if(irq_state==2){attempt=limit;break;}
    if(irq_state==1&&!g->io->l2_stage(ctx-g->cpus,entry_event))break;
    if(!nested_sync_irq_window_direct(g,ctx,primary,want_window))break;
   }
#ifdef SYLE_L2_TSC_SCALING
   if(g->io->sequence_valid&&!nested_tsc_revalidate(g,ctx))break;
#endif
   if(g->smp){
    uint64_t ticks;
    if(!nested_preempt_ticks(g,ctx,&ticks)||!g->io->wr(0x482e,ticks))break;
   }
   ctx->l1_native->resume=ctx->cpu.launched;
   if(auto *hc=nested_hvcpu(g,ctx); hc&&hc->bound_pcpu()>=0){
    const uint64_t l1_gpa=(ctx->vmcs.current!=NVMX_NONE)?ctx->vmcs.current:ctx->vmcs.vmcs_region;
    if(!hc->nested_l2_active()&&hc->enter_nested_l2(l1_gpa,ctx->cpu.page,false,0)!=syle::hv_status::ok){
     ctx->l1_native->resume=previous_resume;
     break;
    }
    if(!hc->on_bound_pcpu()){
     outcome=g->io->enter(ctx,attempt==0);
    }else{
     syle::hv_exit l2_exit{};
     const auto rst=hc->run(l2_exit);
     if(rst==syle::hv_status::unsupported){
      outcome=g->io->enter(ctx,attempt==0);
     }else if(rst==syle::hv_status::host_dirty){
      if(ctx->l1_state)ctx->l1_state->host_dirty=true;
      outcome=LVS_HOST_DIRTY;
     }else{
      outcome=(rst==syle::hv_status::ok)?LVS_EXIT:LVS_ENTRY_FAILED;
      if(rst==syle::hv_status::ok&&ctx->l1_native)ctx->l1_native->entry_status=1;
     }
    }
   }else{
    outcome=g->io->enter(ctx,attempt==0);
   }
   ctx->l1_native->resume=previous_resume;
  }
  if(outcome==LVS_HOST_DIRTY||!g->io->host_safe())glue_fatal(g);
  if(outcome!=LVS_EXIT||ctx->l1_native->entry_status!=1){
   g->io->rd(0x4400,&ctx->entry.vm_instruction_error);break;
  }
  ctx->cpu.launched=true;
  if(!g->io->rd(0x4402,&ctx->entry.reason)||!g->io->rd(0x6400,&ctx->entry.qualification))break;
  if(g->io->debug_exit)g->io->debug_exit(ctx);
  ctx->entry.entered=!(ctx->entry.reason>>31);
  if(!ctx->entry.entered)break;
#ifdef SYLE_TRACE_L2_CLOCK
  if(ctx->entry.trace_timer_pending){
   uint64_t vectoring;
   if(!g->io->rd(0x4408,&vectoring))break;
   if((vectoring&0x800007ffu)!=0x800000ecu){
    if(g->io->timer_trace)g->io->timer_trace(ctx,VMX_GLUE_TIMER_DELIVER);
    ctx->entry.trace_timer_pending=false;
   }
  }
#endif
  int cache_intercept=nested_cache_intercept(ctx);
  if(cache_intercept<0)break;
  if(cache_intercept){reflect=nested_save_exit(g);break;}
  if(ctx->entry.reason==29){
   uint64_t primary,regs[16],ip,fl,sz,cs;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<23)){reflect=nested_save_exit(g);break;}
   if(!g->io->rd(0x0802,&cs)||(cs&3)||!g->io->rd(0x681e,&ip)||!g->io->rd(0x6820,&fl)||!g->io->rd(0x440c,&sz))break;
   for(unsigned i=0;i<16;i++)if(!g->io->read_reg(ctx->l1_native->gpr,i,&regs[i]))goto done;
   if(!g->io->debug_apply(ctx,regs,ip,fl,ctx->entry.qualification,sz))break;
   unsigned reg=(ctx->entry.qualification>>8)&15;
   if((ctx->entry.qualification&16)&&reg!=4&&!g->io->write_reg(ctx->l1_native->gpr,reg,regs[reg]))break;
   if(!g->io->wr(0x4016,0))break;
   continue;
  }
  if(g->io->pmu_rdpmc&&ctx->entry.reason==15){
   uint64_t primary,cs,ip,len,count,flags;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<11)){reflect=nested_save_exit(g);break;}
   if(!g->io->rd(0x0802,&cs)||!g->io->rd(0x681e,&ip)||!g->io->rd(0x440c,&len)||len!=2||!g->io->rd(0x6820,&flags))break;
   if(!g->io->pmu_rdpmc(ctx,cs&3,&count)){
    if(!g->io->wr(0x4018,0)||!g->io->wr(0x4016,0x80000b0d))break;
   }else{
    ctx->l1_native->gpr[0]=(uint32_t)count;
    ctx->l1_native->gpr[3]=count>>32;
    if(!g->io->wr(0x681e,ip+len)||!g->io->wr(0x6820,flags&~UINT64_C(0x10000))||!g->io->wr(0x4016,0))break;
   }
   continue;
  }
  if(ctx->entry.reason==16){
   uint64_t primary;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<12)){reflect=nested_save_exit(g);break;}
   if(!nested_rdtsc(g)||!g->io->wr(0x4016,0))break;
   continue;
  }
  if(g->ordering_cache&&ctx->entry.reason==54&&long_mode){
   uint64_t cs,ip,len,flags,blocking;
   if(ctx->entry.qualification||!g->io->rd(0x0802,&cs)||(cs&3)||!g->io->rd(0x681e,&ip)||
      !g->io->rd(0x440c,&len)||len!=2||ip>UINT64_MAX-len||!g->io->rd(0x6820,&flags)||
      (flags&(1u<<8))||!g->io->rd(0x4824,&blocking)||(blocking&~UINT64_C(0xb))||
      (blocking&3)==3||((blocking&1)&&!(flags&0x200)))break;
   /* Legacy ordering-only policy; device coherency is not established here. */
   if(!nested_cache_complete(g,ctx,ip+len,flags,blocking,true))break;
   continue;
  }
  if(ctx->entry.reason==54&&unrestricted&&!long_mode){
   uint64_t ip,len;
   if(ctx->entry.qualification||!g->io->rd(0x681e,&ip)||!g->io->rd(0x440c,&len)||len!=2||ip>UINT64_MAX-len||
      !nested_cache_complete(g,ctx,ip+len,0,0,false))break;
   continue;
  }
#if NESTED_L1_CPUS > 2
  if(ctx->entry.reason==40){
   uint64_t primary,len,rip,flags;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<30)){reflect=nested_save_exit(g);break;}
   if(!g->io->rd(0x440c,&len)||!len||len>15||!g->io->rd(0x681e,&rip)||rip>UINT64_MAX-len||
      !g->io->rd(0x6820,&flags)||!g->io->wr(0x681e,rip+len)||!g->io->wr(0x6820,flags&~UINT64_C(0x10000))||
      !nested_reentry_event(g,ctx))break;
   /* Yield immediately. Give peers a bounded head start when the AP
    * cannot receive L2 interrupts, as at Linux's early CPU barriers. */
   if(!(flags&0x200))ctx->pause_backoff=8;
   attempt=limit;
   break;
  }
#endif
  if(ctx->entry.reason==52){
   if(!g->smp)break;
#ifdef SYLE_NESTED_VMX_TIMER
   if(g->virtual_timer&&ctx->entry.timer_enabled){
    uint64_t tsc;
    if(!g->io->clock_sample(nullptr,&tsc))break;
    if(tsc>=ctx->entry.timer_deadline){
     reflect=nested_save_exit(g);
#ifdef SYLE_TRACE_L2_CLOCK
     if(reflect)if(g->io->timer_trace)g->io->timer_trace(ctx,VMX_GLUE_TIMER_EXPIRED);
#endif
     break;
    }
   }
#endif
   if(!nested_reentry_event(g,ctx))break;
   if(was_prefetched&&g->io->has_event&&g->io->has_event(ctx-g->cpus))continue;
   attempt=limit;
   break;
  }
  if(ctx->entry.reason==7){
   uint64_t primary;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<2)){reflect=nested_save_exit(g);break;}
   if(!nested_reentry_event(g,ctx))break;
   continue;
  }
  if(ctx->entry.reason==12){
   uint64_t primary,len,rip,flags,block;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<7)){reflect=nested_save_exit(g);break;}
   if(!g->io->rd(0x440c,&len)||len!=1||!g->io->rd(0x681e,&rip)||rip>UINT64_MAX-1||
      !g->io->rd(0x6820,&flags)||(flags&(1u<<8))||!g->io->rd(0x4824,&block)||(block&~UINT64_C(0xb))||
      ((flags&0x10000)&&!g->io->wr(0x6820,flags&~UINT64_C(0x10000)))||
      ((block&3)&&!g->io->wr(0x4824,block&~UINT64_C(3)))||
      !g->io->wr(0x681e,rip+1)||!nested_reentry_event(g,ctx))break;
   ctx->entry.halted=true;
   ctx->entry.halt_if=(flags&0x200)!=0;
   attempt=limit;
   break;
  }
  if(ctx->entry.reason==28&&long_mode&&(ctx->entry.qualification&15)==8&&
     g->io->irq_active&&g->io->irq_active()){
   uint64_t primary,cs,ip,len,flags,block,value=0;
   unsigned access=(ctx->entry.qualification>>4)&3,reg=(ctx->entry.qualification>>8)&15;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if((primary&(1u<<(access?20:19)))||
      (g->io->rd(0x6820,&flags)&&(flags&(1u<<8)))){reflect=nested_save_exit(g);break;}
   if((ctx->entry.qualification&~UINT64_C(0xf3f))||access>1||!g->io->rd(0x0802,&cs)||(cs&3)||
      !g->io->rd(0x681e,&ip)||!g->io->rd(0x440c,&len)||!len||len>15||ip>UINT64_MAX-len||
      !g->io->rd(0x6820,&flags)||!g->io->rd(0x4824,&block)||(block&~UINT64_C(0xb)))break;
   if(access==0){
    if(!g->io->read_reg(ctx->l1_native->gpr,reg,&value))break;
    if(value>15){if(!g->io->wr(0x4018,0)||!g->io->wr(0x4016,0x80000b0d))break;continue;}
    if(!g->io->cr8(ctx-g->cpus,true,&value))break;
   }else{
    if(!g->io->cr8(ctx-g->cpus,false,&value)||
       !g->io->write_reg(ctx->l1_native->gpr,reg,value))break;
   }
   if(((flags&0x10000)&&!g->io->wr(0x6820,flags&~UINT64_C(0x10000)))||
      ((block&3)&&!g->io->wr(0x4824,block&~UINT64_C(3)))||
      !g->io->wr(0x681e,ip+len)||!nested_reentry_event(g,ctx))break;
   continue;
  }
  if(ctx->entry.reason!=48){
   if(ctx->entry.reason==18||ctx->entry.reason==30||ctx->entry.reason==10||
      ctx->entry.reason==55||ctx->entry.reason==14||ctx->entry.reason==28||ctx->entry.reason==31||ctx->entry.reason==32)reflect=nested_save_exit(g);
   if(ctx->entry.reason==0){
    uint64_t info,bitmap;
    if(g->io->rd(0x4404,&info)&&(info&0x800007ffu)==0x8000030du&&
       nvmx_peek(&ctx->vmcs,0x4004,&bitmap)&&(bitmap&(1u<<13)))reflect=nested_save_exit(g);
   }
   break;
  }
  if(!g->io->rd(0x2400,&ctx->entry.gpa))break;
  const struct nested_ept_policy policy={ctx->vmcs.physical_bits,g->shadow_large,g->shadow_large};
  uint64_t base=ctx->entry.gpa&~UINT64_C(4095);
  struct nested_ept_result resolved=nested_ept_walk_memory_classified(ctx->entry.eptp12,base,
    1,g->io->ram_page,nullptr,&policy);
  /* EPT12 reached a device leaf. Never give EPT02 a host device page. */
  if(g->io->device_access&&resolved.status==NESTED_EPT_L0_BACKING_DENIED&&resolved.leaf_resolved&&
     (resolved.l1_gpa==UINT64_C(0xfee00000)||resolved.l1_gpa==UINT64_C(0xfed00000)||
      resolved.l1_gpa==UINT64_C(0xfec00000))){
   unsigned access=ctx->entry.qualification&7;
   if((access&resolved.effective12)!=access)resolved.status=NESTED_EPT_L1_DENIED;
   else if((access==1||access==2)&&g->io->device_access(ctx,resolved.l1_gpa))continue;
  }
  resolved=nested_sparse_walk_access(resolved,ctx->entry.qualification&7);
  ctx->entry.walk_status=resolved.status;
  if(resolved.status==NESTED_EPT_MISCONFIG){
   /* KVM encodes MMIO in deliberately misconfigured EPT12 entries. */
   ctx->entry.reason=49;ctx->entry.qualification=0;
   reflect=nested_save_exit(g);break;
  }
  if(resolved.status==NESTED_EPT_L1_DENIED){
   ctx->entry.qualification=(ctx->entry.qualification&0x187)|((uint64_t)resolved.effective12<<3);
   reflect=nested_save_exit(g);break;
  }
  if(resolved.status!=NESTED_EPT_OK)break;
  if(g->shadow_large){
   if(!nested_win_ept_fill_2m(g,ctx,base,&resolved)){
   syle::diag::direct();
   log_text("NESTED.fill l1_gpa=");log_hex(resolved.l1_gpa);log_text(" leaf_type=");log_hex(resolved.leaf_type);
   log_text(" ignore_pat=");log_hex(resolved.ignore_pat);log_text(" walk_type=");log_hex(resolved.walk_type);
   log_text(" perms12=");log_hex(resolved.effective12);log_text(" perms02=");log_hex(resolved.effective02);
   log_text("\n");break;
   }
  }else{
  /* Keep the composed EPT bounded as the guest touches fresh pages. */
  if(ctx->composed_budget.pages>502&&!nested_ept_sparse_reset(&ctx->composed))break;
  ctx->entry.fill_status=nested_ept_sparse_fill(&ctx->composed,base,&resolved);
  if(ctx->entry.fill_status==NESTED_SPARSE_EXISTS){
   /* L1 can relax a cached read-only SPTE without an explicit flush. */
   if(!nested_ept_sparse_reset(&ctx->composed))break;
   ctx->entry.fill_status=nested_ept_sparse_fill(&ctx->composed,base,&resolved);
  }
  if(ctx->entry.fill_status!=NESTED_SPARSE_OK){
   syle::diag::direct();
   log_text("NESTED.fill l1_gpa=");log_hex(resolved.l1_gpa);log_text(" leaf_type=");log_hex(resolved.leaf_type);
   log_text(" ignore_pat=");log_hex(resolved.ignore_pat);log_text(" walk_type=");log_hex(resolved.walk_type);
   log_text(" perms12=");log_hex(resolved.effective12);log_text(" perms02=");log_hex(resolved.effective02);
   log_text("\n");break;
  }
  }
  if(!nested_reentry_event(g,ctx))break;
 }
 if(g->smp&&attempt==limit){
   uint64_t pin,exit;
   uint8_t vector;
   if(nvmx_peek(&ctx->vmcs,0x4000,&pin)&&(pin&1)&&
      nvmx_peek(&ctx->vmcs,0x400c,&exit)&&(exit&(1u<<15))&&
      g->io->l1_irq_poll&&g->io->l1_irq_poll(&vector)){
    /* ACK-on-exit consumes the selected L1 LAPIC interrupt. Report its
     * real vector to KVM after committing the saved L2 state. */
    ctx->entry.reason=1;
    ctx->entry.interrupt_vector=vector;
    reflect=nested_save_exit(g)&&g->io->l1_irq_accept(vector);
    goto done;
   }
   /* L0's timer expires while L2 owns the register bank. Keep VMCS02
    * parked and switch the other L1 CPU in. The virtual KVM entry only
    * completes when a real L2 exit is reflected to the owning L1 CPU. */
   ctx->entry.suspended=true;
   if(!g->io->switch_vmcs(ctx->cpu.page,*ctx->l1_page))glue_fatal(g);
   return true;
 }
done:
 if(reflect&&ctx->irq0_cost.pending&&ctx->entry.reason==30){
  uint64_t q=ctx->entry.qualification;
  if((q&0xffff003f)==0x00200000&&(uint8_t)ctx->l1_native->gpr[0]==0x60)ctx->irq0_cost.eoi=true;
  if(ctx->irq0_cost.eoi&&(q&0xffff003f)==0x00210000&&!(ctx->l1_native->gpr[0]&1)){
   uint64_t ticks=(*g->reference)-ctx->irq0_cost.begin;
   ctx->irq0_cost.pending=false;ctx->irq0_cost.elapsed+=ticks;ctx->irq0_cost.samples++;
   ctx->irq0_cost.ops_total+=ctx->irq0_cost.vmx_ops-ctx->irq0_cost.ops_begin;
   if(ticks>=40000)ctx->irq0_cost.over_period++;
   if(ctx->irq0_cost.samples==256||ctx->irq0_cost.samples==1024)g->io->irq0_report();
  }
 }
 if(!reflect)g->io->rd(0x681e,&ctx->entry.exit_rip);
 if(!g->io->switch_vmcs(ctx->cpu.page,*ctx->l1_page))glue_fatal(g);
 if(auto *hc=nested_hvcpu(g,ctx))(void)hc->drain_nested_l2();
 if(reflect)reflect=nested_reflect_host(g);
 if(!reflect){nested_drop_cpu(g);nested_drop_ept(g);}
 return reflect;
}
static bool nested_resume_slice(const vmx_nested_glue *g){
 struct nested_l1_context *ctx=(*g->current);
 if(ctx->cache.failed||ctx->cache.busy){ctx->cache.failed=true;return false;}
 if(!ctx->entry.suspended||!g->io->switch_vmcs(*ctx->l1_page,ctx->cpu.page))return false;
 return nested_execute_slice(g);
}

static void nested_drop_all(const vmx_nested_glue *g,bool keep_suspended){
 if(!g->enabled)return;
 for(unsigned i=0;i<g->cpu_count;i++){
  (*g->current)=&g->cpus[i];
  if(keep_suspended&&(*g->current)->entry.suspended)continue;
  nested_drop_cpu(g);nested_drop_ept(g);
 }
 (*g->current)=g->cpus;
}

}  // namespace

void vmx_nested_glue_drop_cpu(const vmx_nested_glue *g){nested_drop_cpu(g);}
void vmx_nested_glue_drop_ept(const vmx_nested_glue *g){nested_drop_ept(g);}
void vmx_nested_glue_drop_all(const vmx_nested_glue *g,bool keep){nested_drop_all(g,keep);}
bool vmx_nested_glue_reset_shadow(const vmx_nested_glue *g,nested_l1_context *ctx){
 vmx_nested_win_ept_state st{ctx->win_ept.root_hpa,ctx->win_ept.eptp,ctx->win_ept.pages};
 shadow_ctx s{g,ctx};
 const auto io=make_shadow_io(&s);
 const bool ok=vmx_nested_win_ept_reset(&st,&io);
 publish_shadow(ctx,st);
 return ok;
}
bool vmx_nested_glue_reflect_host(const vmx_nested_glue *g){return nested_reflect_host(g);}
bool vmx_nested_glue_reentry_event(const vmx_nested_glue *g,nested_l1_context *ctx){return nested_reentry_event(g,ctx);}
bool vmx_nested_glue_preempt_ticks(const vmx_nested_glue *g,const nested_l1_context *ctx,uint64_t *ticks){
 return nested_preempt_ticks(g,ctx,ticks);
}
bool vmx_nested_glue_run_entry(const vmx_nested_glue *g){return nested_run_entry(g);}
bool vmx_nested_glue_resume_cpu(const vmx_nested_glue *g,unsigned id,bool *resumed){
 *resumed=false;
 if(!g->enabled)return true;
 if(id>=g->cpu_count||!g->cpus||!g->current)return false;
 if(!g->cpus[id].entry.suspended)return true;
 auto *previous=*g->current;
 *resumed=true;*g->current=&g->cpus[id];
 const bool ok=nested_resume_slice(g);
 *g->current=previous;
 return ok;
}
syle_nested_status vmx_nested_glue_handle_insn(const vmx_nested_insn_io *io,uint32_t reason,uint64_t rip,
                                             uint32_t len,uint64_t q,uint64_t flags){
 return vmx_nested_execute_root_insn(io,reason,rip,len,q,flags)?SYLE_NESTED_CONTINUE:SYLE_NESTED_FAULT;
}
syle_nested_status vmx_nested_glue_handle_msr(const vmx_nested_insn_io *io,uint32_t msr,bool write,uint64_t *value){
 if(write||!value)return SYLE_NESTED_FAULT;
 return vmx_nested_read_msr_value(io,msr,value)?SYLE_NESTED_CONTINUE:SYLE_NESTED_FAULT;
}
syle_nested_status vmx_nested_glue_enter_l2_slice(const vmx_nested_glue *g,uint64_t *consumed){
 if(!nested_resume_slice(g))return SYLE_NESTED_FAULT;
 if(consumed)*consumed=1;
 return SYLE_NESTED_CONTINUE;
}

vmx_nested_caps_config vmx_nested_glue_caps(bool extended,bool pmu,uint64_t extra_cr4,
                                          bool smp,uint64_t secondary,bool timer,unsigned timer_shift){
 vmx_nested_caps_config caps{};
 caps.windows_profile=extended;
 caps.pmu_available=extended&&pmu;
 caps.extra_cr4=extended?extra_cr4:0;
 caps.secondary_tsc_scaling=smp&&(secondary&(UINT64_C(1)<<39));
 caps.vmx_timer_enabled=timer;
 caps.timer_shift=timer?timer_shift:0;
 return caps;
}

bool vmx_nested_glue_bind(vmx_nested_engine *engine,const vmx_nested_host_hooks *hooks,
                         bool smp,syle_nested_ops *ops){
 if(!hooks)return false;
 auto bound=*hooks;
 if(!smp)bound.enter_l2_slice=nullptr;
 return vmx_nested_engine_bind(engine,&bound,ops);
}

bool vmx_nested_glue_ram_page(const vmx_nested_ept01_page *p,uint64_t *hpa,const uint64_t **view,uint8_t *perms){
 if(!p||!hpa||!view||!perms||!p->map_page||!p->owns_page)return false;
 for(auto index:p->indices)if(index>=512)return false;
 for(unsigned i=0;i<3;i++){
  const auto *parent=static_cast<const uint64_t *>(p->map_page(p->ctx,p->tables[i]));
  if(!parent||parent[p->indices[i]]!=(p->tables[i+1]|7))return false;
 }
 const auto *pt=static_cast<const uint64_t *>(p->map_page(p->ctx,p->tables[3]));
 // EPT02 currently maps WB RAM only. Reject other EPT01 cache types.
 if(!pt||pt[p->indices[3]]!=(p->ram|0x37)||!p->owns_page(p->ctx,p->ram))return false;
 const auto *ram=static_cast<const uint64_t *>(p->map_page(p->ctx,p->ram));
 if(!ram)return false;
 *perms=7;*hpa=p->ram;*view=ram;return true;
}

bool vmx_nested_glue_ram_address(const nested_l1_context *ctx,uint64_t gpa,unsigned access,
                                bool (*ram_page)(void *,uint64_t,uint8_t,uint64_t *,const uint64_t **,uint8_t *),
                                void *ram_ctx,uint64_t *l1){
 if(!ctx||!ram_page||!l1)return false;
 const nested_ept_policy policy{ctx->vmcs.physical_bits,true,true};
 const auto r=nested_ept_walk_memory_classified(ctx->entry.eptp12,gpa,access,ram_page,ram_ctx,&policy);
 if(r.status!=NESTED_EPT_OK||!r.leaf_resolved)return false;
 *l1=r.l1_gpa;return true;
}

bool vmx_nested_glue_device_state(const vmx_nested_glue *g,nested_l1_context *ctx,vmx_nested_device_state *out){
 if(!g||!g->io||!ctx||!ctx->l1_native||!out||!g->io->rd||!g->io->read_reg)return false;
 vmx_nested_device_state next{};
 auto *s=&next;
 const auto rd=g->io->rd;
 uint64_t ss,ds,es,vector;
 if(!rd(0x0802,&s->cs)||(s->cs&3)||!rd(0x4816,&s->ar)||!(s->ar&(1u<<13))||
    !rd(0x6808,&s->cs_base)||!rd(0x680a,&ss)||!rd(0x680c,&ds)||!rd(0x6806,&es)||ss||ds||es||
    !rd(0x6800,&s->cr0)||!rd(0x6802,&s->cr3)||!rd(0x6804,&s->cr4)||!rd(0x2806,&s->efer)||
    !rd(0x4408,&vector)||(vector&(1u<<31))||!rd(0x640a,&s->gla)||!rd(0x681e,&s->rip)||
    !rd(0x6820,&s->flags)||(s->flags&(1u<<8))||!rd(0x4824,&s->block)||(s->block&~UINT64_C(0xb)))return false;
 for(unsigned i=0;i<16;i++)if(!g->io->read_reg(ctx->l1_native->gpr,i,&s->regs[i]))return false;
 *out=next;
 return true;
}

bool vmx_nested_glue_device_retire(const vmx_nested_glue *g,nested_l1_context *ctx,const vmx_nested_device_state *s,
                                  bool store,unsigned reg,uint64_t value,uint64_t next_rip){
 if(!g||!g->io||!ctx||!ctx->l1_native||!s||!g->io->wr)return false;
 if(!store&&(reg>=16||!g->io->write_reg||!g->io->write_reg(ctx->l1_native->gpr,reg,value)))return false;
 const auto wr=g->io->wr;
 return (!(s->flags&0x10000)||wr(0x6820,s->flags&~UINT64_C(0x10000)))&&
        (!(s->block&3)||wr(0x4824,s->block&~UINT64_C(3)))&&
        wr(0x681e,next_rip)&&vmx_nested_glue_reentry_event(g,ctx);
}

bool vmx_nested_glue_register_burst(nested_l1_context *ctx, const vmx_nested_register_burst_ops *ops) {
    if (!ctx || !ops || !ops->gpr || !ops->entry_status || !ops->resume || !ops->events_idle ||
        !ops->read_field || !ops->write_field || !ops->read_reg || !ops->write_reg ||
        !ops->can_enter || !ops->enter)
        return false;
    for (unsigned burst = 0; burst < 32u && *ops->entry_status == 1u; ++burst) {
        if (!ops->events_idle(ops->ctx))
            return false;
        uint64_t reason = 0, info = 0, flags = 0, rip = 0, len = 0, cs = 0, ar = 0, base = 0, block = 0, vector = 0, event = 0;
        if (!ops->read_field(ops->ctx, 0x4402u, &reason))
            return false;
        if (reason != 23u && reason != 25u)
            break;
        if (!ops->read_field(ops->ctx, 0x440eu, &info) || !ops->read_field(ops->ctx, 0x6820u, &flags))
            return false;
        const unsigned data = static_cast<unsigned>((info >> 3u) & 15u);
        const unsigned field = static_cast<unsigned>((info >> 28u) & 15u);
        if (!(info & (1u << 10u)) || (flags & (512u | 256u)) || field == 4u || data == 4u)
            break;
        if (!ops->read_field(ops->ctx, 0x0802u, &cs) || !ops->read_field(ops->ctx, 0x4816u, &ar) ||
            !ops->read_field(ops->ctx, 0x6808u, &base) || !ops->read_field(ops->ctx, 0x4824u, &block) ||
            !ops->read_field(ops->ctx, 0x4408u, &vector) || !ops->read_field(ops->ctx, 0x4016u, &event) ||
            !ops->read_field(ops->ctx, 0x440cu, &len) || !ops->read_field(ops->ctx, 0x681eu, &rip))
            return false;
        if ((cs & 3u) || (ar & ~UINT64_C(1)) != 0xa09au || base || block || (vector >> 31u) || event ||
            (len != 3u && len != 4u) || rip > UINT64_MAX - len ||
            (((rip + len) >> 47u) != 0u && ((rip + len) >> 47u) != 0x1ffffu))
            break;
        nvmx_request request{};
        request.op = (reason == 23u) ? NVMX_READ : NVMX_WRITE;
        request.flags = flags;
        if (!ops->read_reg(ops->gpr, field, &request.field) ||
            !ops->read_reg(ops->gpr, data, &request.value))
            return false;
        const nvmx_result result = nvmx_execute(&ctx->vmcs, request);
        if (result.status != NVMX_SUCCESS && result.status != NVMX_FAIL_VALID && result.status != NVMX_FAIL_INVALID)
            return false;
        if (result.status == NVMX_SUCCESS && reason == 23u && !ops->write_reg(ops->gpr, data, result.value))
            return false;
        if (!ops->write_field(ops->ctx, 0x6820u, result.flags) ||
            !ops->write_field(ops->ctx, 0x681eu, rip + len))
            return false;
        ctx->last_field = request.field;
        ctx->irq0_cost.vmx_ops++;
        if (ops->vcpu_entries)
            (*ops->vcpu_entries)++;
        if (ops->ap_entries)
            (*ops->ap_entries)++;
        *ops->resume = 1u;
        if (!ops->can_enter(ops->ctx) || !ops->enter(ops->ctx))
            return false;
    }
    return true;
}

extern "C" bool vmx_nested_glue_device_access(const vmx_nested_glue *g,
                                              nested_l1_context *ctx,
                                              uint64_t base,
                                              const vmx_nested_device_access_ops *ops) {
    if (!g || !ctx || !ops || !ops->decode_validate)
        return false;
    vmx_nested_device_state state{};
    if (!vmx_nested_glue_device_state(g, ctx, &state))
        return false;
    uint8_t bytes[15]{};
    size_t size = 0;
    bool decoded = false;
    uint64_t linear = 0, next_rip = 0, store_value = 0;
    unsigned width = 0, reg = 0;
    bool write = false;
    if (!ops->decode_validate(ops->ctx, &state, ctx->entry.qualification, ctx->entry.gpa,
                              bytes, &size, &decoded, &linear, &next_rip,
                              &width, &write, &reg, &store_value)) {
        uint64_t opcode = 0;
        const size_t lim = size < 4u ? size : 4u;
        for (size_t i = 0; i < lim; ++i)
            opcode |= static_cast<uint64_t>(bytes[i]) << (8u * i);
        if (ops->log_decode_fail)
            ops->log_decode_fail(ops->ctx, size, opcode, state.gla, decoded, linear, width);
        return false;
    }
    const unsigned off = static_cast<unsigned>(ctx->entry.gpa & 4095u);
    uint64_t value64 = store_value;
    if (base == UINT64_C(0xfee00000)) {
        uint32_t value32 = static_cast<uint32_t>(value64);
        if (width != 4u || !ops->access_lapic || !ops->access_lapic(ops->ctx, off, write, &value32))
            return false;
        value64 = value32;
    } else if (base == UINT64_C(0xfec00000)) {
        uint32_t value32 = static_cast<uint32_t>(value64);
        if (width != 4u || !ops->access_ioapic || !ops->access_ioapic(ops->ctx, off, write, &value32))
            return false;
        value64 = value32;
    } else if (base == UINT64_C(0xfed00000)) {
        return ops->access_hpet && ops->access_hpet(ops->ctx, &state, off, width, write, value64);
    } else {
        return false;
    }
    return vmx_nested_glue_device_retire(g, ctx, &state, write, reg, value64, next_rip);
}

namespace {

bool nested_fwd_vmcs_read(void *raw, uint32_t field, uint64_t *val) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->vmcs_read && cfg->vmcs_read(cfg->insn_ctx, field, val);
}

bool nested_fwd_vmcs_write(void *raw, uint32_t field, uint64_t val) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->vmcs_write && cfg->vmcs_write(cfg->insn_ctx, field, val);
}

bool nested_fwd_gpr_read(void *raw, unsigned reg, uint64_t *val) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->gpr_read && cfg->gpr_read(cfg->insn_ctx, reg, val);
}

bool nested_fwd_gpr_write(void *raw, unsigned reg, uint64_t val) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->gpr_write && cfg->gpr_write(cfg->insn_ctx, reg, val);
}

bool nested_fwd_cs_identity(void *raw, uint64_t cs, uint64_t ar) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->cs_identity && cfg->cs_identity(cfg->insn_ctx, cs, ar);
}

size_t nested_fwd_fetch_insn(void *raw, uint64_t rip, uint8_t out[15]) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return (cfg && cfg->fetch_insn) ? cfg->fetch_insn(cfg->insn_ctx, rip, out) : 0u;
}

bool nested_fwd_translate_gva(void *raw, uint64_t ea, bool write, uint64_t *gpa) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->translate_gva && cfg->translate_gva(cfg->insn_ctx, ea, write, gpa);
}

bool nested_fwd_ram_range(void *raw, uint64_t gpa, size_t len) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->ram_range && cfg->ram_range(cfg->insn_ctx, gpa, len);
}

bool nested_fwd_read_ram(void *raw, uint64_t gpa, void *out, size_t len) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->read_ram && cfg->read_ram(cfg->insn_ctx, gpa, out, len);
}

bool nested_fwd_write_ram(void *raw, uint64_t gpa, const void *src, size_t len) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->write_ram && cfg->write_ram(cfg->insn_ctx, gpa, src, len);
}

bool nested_check_other_cpu_owns(void *raw, uint64_t page) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    if (!cfg || !cfg->cpus || !cfg->current || !*cfg->current)
        return false;
    return syle_nested_other_cpu_owns_region(cfg->cpus, cfg->cpu_count, *cfg->current, page);
}

syle_nested_status nested_bound_handle_insn(void *raw, uint32_t cpu_id, uint32_t reason, uint64_t rip,
                                            uint32_t insn_len, uint64_t qualification, uint64_t rflags) noexcept {
    (void)cpu_id;
    const auto *b = static_cast<const syle_nested_binding *>(raw);
    if (!b || !b->snapshot)
        return SYLE_NESTED_FAULT;
    const syle_nested_config cfg = b->snapshot(b->cb_ctx);
    return syle_nested_handle_insn(&cfg, reason, rip, insn_len, qualification, rflags);
}

syle_nested_status nested_bound_handle_msr(void *raw, uint32_t cpu_id, uint32_t msr, bool write,
                                           uint64_t *value) noexcept {
    (void)cpu_id;
    const auto *b = static_cast<const syle_nested_binding *>(raw);
    if (!b || !b->snapshot)
        return SYLE_NESTED_FAULT;
    const syle_nested_config cfg = b->snapshot(b->cb_ctx);
    return syle_nested_handle_msr(&cfg, msr, write, value);
}

syle_nested_status nested_bound_enter_l2_slice(void *raw, uint32_t cpu_id, uint64_t budget,
                                               uint64_t *consumed) noexcept {
    (void)cpu_id;
    (void)budget;
    const auto *b = static_cast<const syle_nested_binding *>(raw);
    if (!b || !b->snapshot)
        return SYLE_NESTED_FAULT;
    const syle_nested_config cfg = b->snapshot(b->cb_ctx);
    return syle_nested_enter_l2_slice(&cfg, consumed);
}

bool nested_bound_quiesce(void *raw) noexcept {
    const auto *b = static_cast<const syle_nested_binding *>(raw);
    if (!b || !b->snapshot)
        return false;
    const syle_nested_config cfg = b->snapshot(b->cb_ctx);
    syle_nested_drop_all(&cfg, true);
    return true;
}

bool nested_bound_release(void *raw) noexcept {
    const auto *b = static_cast<const syle_nested_binding *>(raw);
    if (!b || !b->snapshot)
        return false;
    const syle_nested_config cfg = b->snapshot(b->cb_ctx);
    syle_nested_drop_all(&cfg, false);
    return true;
}

}  // namespace

extern "C" {

struct vmx_nested_caps_config syle_vm_nested_build_caps(const struct syle_nested_config *cfg) {
    if (!cfg)
        return vmx_nested_caps_config{};
    return vmx_nested_glue_caps(cfg->extended_caps, cfg->pmu_available, cfg->extra_cr4, cfg->smp,
                                cfg->secondary_caps, cfg->virtual_timer, cfg->cap_timer_shift);
}

struct vmx_nested_glue syle_vm_nested_build_glue(const struct syle_nested_config *cfg) {
    vmx_nested_glue g{};
    if (!cfg)
        return g;
    g.io = cfg->glue_io;
    g.cpus = cfg->cpus;
    g.current = cfg->current;
    g.plan = cfg->plan;
    g.reference = cfg->reference;
    g.tsc_origin = cfg->tsc_origin;
    g.vmxon_page = cfg->vmxon_page;
    g.host_vmcs = cfg->host_vmcs;
    g.vmx_basic = cfg->vmx_basic;
    g.primary_caps = cfg->primary_caps;
    g.secondary_caps = cfg->secondary_caps;
    g.extra_cr4_mask = cfg->extra_cr4_mask;
    g.cpu_count = cfg->cpu_count;
    g.physical_bits = cfg->physical_bits;
    g.timer_shift = cfg->timer_shift;
    g.enabled = cfg->enabled;
    g.smp = cfg->smp;
    g.shadow_large = cfg->shadow_large;
    g.virtual_vpid = cfg->virtual_vpid;
    g.switched_pmu = cfg->switched_pmu;
    g.ordering_cache = cfg->ordering_cache;
    g.virtual_timer = cfg->virtual_timer;
    g.yield_on_pause = cfg->yield_on_pause;
    g.hv_cpus = cfg->hv_cpus;
    return g;
}

bool syle_nested_other_cpu_owns_region(const struct nested_l1_context *cpus, unsigned cpu_count,
                                       const struct nested_l1_context *current, uint64_t page) {
    if (!cpus || !current)
        return false;
    const nvmx *cur = &current->vmcs;
    for (unsigned i = 0; i < cpu_count; ++i) {
        const nvmx *o = &cpus[i].vmcs;
        if (o != cur && o->root &&
            (page == o->on_region || (o->active && page == o->current) ||
             vmx_nested_find_parked(const_cast<nvmx *>(cpus[i].parked_vmcs), NESTED_PARKED_VMCS, page) != nullptr)) {
            return true;
        }
    }
    return false;
}

struct vmx_nested_insn_io syle_vm_nested_build_insn_io(const struct syle_nested_config *cfg) {
    vmx_nested_insn_io io{};
    if (!cfg || !cfg->current || !*cfg->current)
        return io;
    nested_l1_context *ctx = *cfg->current;
    io.ctx = const_cast<syle_nested_config *>(cfg);
    io.vmcs = &ctx->vmcs;
    io.parked_vmcs = ctx->parked_vmcs;
    io.parked_count = NESTED_PARKED_VMCS;
    io.last_field = &ctx->last_field;
    io.vmx_ops_counter = &ctx->irq0_cost.vmx_ops;
    io.caps = syle_vm_nested_build_caps(cfg);
    io.l1_vmxe_active = ctx->l1_mode && ((ctx->l1_mode->cr4 & 0x2000u) != 0u);
    io.l1_ia32e = ctx->l1_mode && ctx->l1_mode->ia32e;
    io.l1_pic_active = cfg->l1_pic_active;
    io.vmcs_read = cfg->vmcs_read ? nested_fwd_vmcs_read : nullptr;
    io.vmcs_write = cfg->vmcs_write ? nested_fwd_vmcs_write : nullptr;
    io.gpr_read = cfg->gpr_read ? nested_fwd_gpr_read : nullptr;
    io.gpr_write = cfg->gpr_write ? nested_fwd_gpr_write : nullptr;
    io.cs_identity = cfg->cs_identity ? nested_fwd_cs_identity : nullptr;
    io.fetch_insn = cfg->fetch_insn ? nested_fwd_fetch_insn : nullptr;
    io.translate_gva = cfg->translate_gva ? nested_fwd_translate_gva : nullptr;
    io.ram_range = cfg->ram_range ? nested_fwd_ram_range : nullptr;
    io.read_ram = cfg->read_ram ? nested_fwd_read_ram : nullptr;
    io.write_ram = cfg->write_ram ? nested_fwd_write_ram : nullptr;
    io.other_cpu_owns_region = nested_check_other_cpu_owns;
    return io;
}

bool syle_nested_reset_shadow_all(const struct syle_nested_config *cfg) {
    if (!cfg || !cfg->cpus)
        return false;
    const vmx_nested_glue g = syle_vm_nested_build_glue(cfg);
    for (unsigned id = 0; id < cfg->cpu_count; ++id) {
        if (!vmx_nested_glue_reset_shadow(&g, &cfg->cpus[id]))
            return false;
    }
    return true;
}

void syle_nested_drop_all(const struct syle_nested_config *cfg, bool keep_suspended) {
    if (!cfg || !cfg->enabled)
        return;
    const vmx_nested_glue g = syle_vm_nested_build_glue(cfg);
    vmx_nested_glue_drop_all(&g, keep_suspended);
}

bool syle_nested_reentry_event(const struct syle_nested_config *cfg, struct nested_l1_context *ctx) {
    if (!cfg || !ctx)
        return false;
    const vmx_nested_glue g = syle_vm_nested_build_glue(cfg);
    return vmx_nested_glue_reentry_event(&g, ctx);
}

enum syle_nested_status syle_nested_handle_insn(const struct syle_nested_config *cfg, uint32_t reason,
                                                uint64_t rip, uint32_t insn_len, uint64_t qualification,
                                                uint64_t rflags) {
    if (!cfg)
        return SYLE_NESTED_FAULT;
    const vmx_nested_glue glue = syle_vm_nested_build_glue(cfg);
    vmx_nested_insn_io io = syle_vm_nested_build_insn_io(cfg);
    io.execution = &glue;
    return vmx_nested_glue_handle_insn(&io, reason, rip, insn_len, qualification, rflags);
}

enum syle_nested_status syle_nested_handle_msr(const struct syle_nested_config *cfg, uint32_t msr, bool write,
                                               uint64_t *value) {
    if (!cfg)
        return SYLE_NESTED_FAULT;
    const vmx_nested_insn_io io = syle_vm_nested_build_insn_io(cfg);
    return vmx_nested_glue_handle_msr(&io, msr, write, value);
}

enum syle_nested_status syle_nested_enter_l2_slice(const struct syle_nested_config *cfg, uint64_t *consumed) {
    if (!cfg)
        return SYLE_NESTED_FAULT;
    const vmx_nested_glue g = syle_vm_nested_build_glue(cfg);
    return vmx_nested_glue_enter_l2_slice(&g, consumed);
}

bool syle_nested_bind_ops(struct vmx_nested_engine *engine, struct syle_nested_binding *binding, bool smp,
                          struct syle_nested_ops *ops) {
    if (!engine || !binding || !binding->snapshot || !ops)
        return false;
    vmx_nested_host_hooks hooks{};
    hooks.ctx = binding;
    hooks.handle_insn = nested_bound_handle_insn;
    hooks.handle_msr = nested_bound_handle_msr;
    hooks.enter_l2_slice = smp ? nested_bound_enter_l2_slice : nullptr;
    hooks.quiesce = nested_bound_quiesce;
    hooks.release = nested_bound_release;
    return vmx_nested_glue_bind(engine, &hooks, smp, ops);
}

bool syle_nested_rdtsc_fields(const struct vmx_nested_rdtsc_result *res, uint64_t *cs,
                              uint64_t *sample_tsc, uint64_t *offset, uint64_t *value) {
    if (!res || !cs || !sample_tsc || !offset || !value)
        return false;
    *cs = res->cs;
    *sample_tsc = res->sample_tsc;
    *offset = res->offset;
    *value = res->value;
    return true;
}

uint64_t syle_nested_context_page(const struct nested_l1_context *ctx) {
    return ctx ? ctx->cpu.page : 0u;
}

unsigned syle_nested_context_index(const struct nested_l1_context *base,
                                   const struct nested_l1_context *cur) {
    if (!base || !cur || cur < base)
        return ~0u;
    return static_cast<unsigned>(cur - base);
}

bool syle_nested_context_take_pause_backoff(struct nested_l1_context *base, unsigned id) {
#if NESTED_L1_CPUS > 2
    if (!base || !base[id].pause_backoff)
        return false;
    --base[id].pause_backoff;
    return true;
#else
    (void)base;
    (void)id;
    return false;
#endif
}

bool syle_nested_context_is_suspended(const struct nested_l1_context *base, unsigned id) {
    return base && base[id].entry.suspended;
}

}  // extern "C"
