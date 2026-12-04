#include "../../hvpp/hv/vmx/nested/vmx_nested_runtime.h"
/* Each L1 CPU owns its VMCS02 and the EPT composed for its active EPTP12.
 * VMCS12 host fields and guest MSR-list addresses stay virtual. */
#include "../../hvpp/hv/vmx/nested/vmx_nested_vmcs_state.h"
#include "../../hvpp/hv/vmx/nested/vmx_nested_shadow_ept.h"
static bool nested_batch_add(struct nested_vmcs_batch *b,uint32_t field,uint64_t value){
 return vmx_nested_batch_add(b,field,value);
}
static bool nested_batch_exec(struct nested_vmcs_batch *b,bool write){
#ifdef SYLE_HOST_PARALLEL
 if(fmp_owner(firmware_vm.nested_current-firmware_vm.nested))return fmp_vmcs_batch(b,write);
#endif
 for(unsigned i=0;i<b->count;i++)
  if(write?!wr(b->entry[i].field,b->entry[i].value):!rd(b->entry[i].field,&b->entry[i].value))return false;
 return true;
}
#ifndef SYLE_WINDOWS_GUEST
static bool nested_page_alloc(void *ctx,struct nested_sparse_page *out){
 struct nested_page_budget *budget=ctx;
 if(budget->pages>=512)return false;
 uint64_t p=alloc(0);if(!p)return false;
 if(p==budget->vmcs||p==host_pool.bsp.host.cpu.page||p==host_pool.bsp.host.vmcs.page||fwm_owned_page(&firmware_vm.memory,p))fatal();
 void *v=map(0,p);
 if(!v||!wb(0,p)){if(!release(0,p))fatal();return false;}
 *out=(struct nested_sparse_page){p,v};budget->pages++;return true;
}
static void nested_page_free(void *ctx,struct nested_sparse_page page){
 struct nested_page_budget *budget=ctx;
 if(!budget->pages||!release(0,page.hpa))fatal();
 budget->pages--;
}
#endif
static bool nested_flush(void *ctx,uint64_t eptp){
 #ifdef SYLE_HOST_PARALLEL
 const struct nested_l1_context *owner=(const void*)((const char*)ctx-
                                                    offsetof(struct nested_l1_context,composed_budget));
 return fmp_nested_invept(owner-firmware_vm.nested,eptp);
#else
 (void)ctx;return host_pool.bsp.ops.invept(host_pool.bsp.ops.context,eptp);
#endif
}

/* L1 RAM remains pinned for the guest lifetime. Within one virtual EPTP
 * hardware may cache translations until INVEPT. No table survives a guest
 * stop, VMXOFF, VMCLEAR or backing release. */
static bool nested_clear(uint64_t page){
#ifdef SYLE_HOST_PARALLEL
 unsigned owner=fmp_owner(firmware_vm.nested_current-firmware_vm.nested);
 if(owner)return fmp_call(owner,FMP_CLEAR,page,0);
#endif
 return host_pool.bsp.ops.vmclear(host_pool.bsp.ops.context,page);
}
static void nested_drop_cpu(void){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 if(ctx->cpu.page&&(!nested_clear(ctx->cpu.page)||
    !release(0,ctx->cpu.page)))fatal();
 ctx->cpu=(__typeof__(ctx->cpu)){0};
 ctx->composed_budget.vmcs=0;
}
#ifdef SYLE_WINDOWS_GUEST
static bool nested_ram_page(void *ctx,uint64_t gpa,uint8_t access,uint64_t *hpa,
                            const uint64_t **view,uint8_t *perms);
static uint64_t nested_sept_alloc(void *c){(void)c;return alloc(0);}
static bool nested_sept_forbid(void *c,uint64_t p,uint64_t vmcs_page){
 (void)c;
 return p==vmcs_page||p==host_pool.bsp.host.cpu.page||p==host_pool.bsp.host.vmcs.page||
        fwm_owned_page(&firmware_vm.memory,p);
}
static uint64_t *nested_sept_map(void *c,uint64_t hpa){(void)c;return map(0,hpa);}
static bool nested_sept_wb(void *c,uint64_t hpa){(void)c;return wb(0,hpa);}
static bool nested_sept_release(void *c,uint64_t hpa){(void)c;return release(0,hpa);}
static bool nested_sept_flush(void *c,uint64_t eptp){
 struct nested_l1_context *ctx=(struct nested_l1_context *)c;
 return nested_flush(&ctx->composed_budget,eptp);
}
static void nested_sept_fatal(void *c){(void)c;fatal();}
static struct vmx_nested_shadow_ept_io nested_sept_io(struct nested_l1_context *ctx){
 return (struct vmx_nested_shadow_ept_io){
  .ctx=ctx,.vmcs_page=ctx?ctx->cpu.page:0,.alloc_page=nested_sept_alloc,
  .is_forbidden_page=nested_sept_forbid,.map_page=nested_sept_map,.wb_page=nested_sept_wb,
  .release_page=nested_sept_release,.flush_ept=nested_sept_flush,.ram_page=nested_ram_page,
  .fatal_abort=nested_sept_fatal,
 };
}
static bool nested_win_ept_reset_ctx(struct nested_l1_context *ctx){
 struct vmx_nested_win_ept_state st={ctx->win_ept.root_hpa,ctx->win_ept.eptp,ctx->win_ept.pages};
 const struct vmx_nested_shadow_ept_io io=nested_sept_io(ctx);
 bool ok=vmx_nested_win_ept_reset(&st,&io);
 ctx->win_ept.root_hpa=st.root_hpa;ctx->win_ept.eptp=st.eptp;ctx->win_ept.pages=st.pages;
 return ok;
}
static bool nested_win_ept_init(struct nested_l1_context *ctx){
 struct vmx_nested_win_ept_state st={ctx->win_ept.root_hpa,ctx->win_ept.eptp,ctx->win_ept.pages};
 const struct vmx_nested_shadow_ept_io io=nested_sept_io(ctx);
 bool ok=vmx_nested_win_ept_init(&st,&io);
 ctx->win_ept.root_hpa=st.root_hpa;ctx->win_ept.eptp=st.eptp;ctx->win_ept.pages=st.pages;
 return ok;
}
#endif
static void nested_drop_ept(void){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
#ifdef SYLE_WINDOWS_GUEST
 if(ctx->win_ept.root_hpa){
  struct vmx_nested_win_ept_state st={ctx->win_ept.root_hpa,ctx->win_ept.eptp,ctx->win_ept.pages};
  const struct vmx_nested_shadow_ept_io io=nested_sept_io(ctx);
  vmx_nested_win_ept_drop(&st,&io);
  ctx->win_ept.root_hpa=st.root_hpa;ctx->win_ept.eptp=st.eptp;ctx->win_ept.pages=st.pages;
 }
#else
 if(ctx->composed.root&&!nested_ept_sparse_destroy(&ctx->composed))fatal();
 if(ctx->composed_budget.pages)fatal();
#endif
 ctx->composed_source=0;
}

static bool nested_ram_page(void *ctx,uint64_t gpa,uint8_t access,uint64_t *hpa,
                            const uint64_t **view,uint8_t *perms){
 (void)ctx;(void)access;
 if((gpa&4095)||!fwm_ram_range(gpa,4096))return false;
 unsigned page=fwm_ram_index(gpa);
 uint64_t p=firmware_vm.memory.ram[page];
 unsigned pd=gpa<FWL_TOP?2:FWM_FLASH_TABLE_START+2+((gpa-FWL_TOP)>>30);
 unsigned slots[]={0,1,pd,4+(page>>9)};
 unsigned indices[]={0,(unsigned)(gpa>>30),(unsigned)((gpa>>21)&511)};
 for(unsigned i=0;i<3;i++){
  const uint64_t *parent=map(0,firmware_vm.memory.tables[slots[i]]);
  if(!parent||parent[indices[i]]!=(firmware_vm.memory.tables[slots[i+1]]|7))return false;
 }
 const uint64_t *pt=map(0,firmware_vm.memory.tables[slots[3]]);
 /* EPT02 currently maps WB RAM only. Reject other EPT01 cache types. */
 if(!pt||pt[page&511]!=(p|0x37)||!fwm_owned_page(&firmware_vm.memory,p))return false;
 *perms=7;*hpa=p;*view=map(0,p);return *view!=NULL;
}

#ifdef SYLE_WINDOWS_GUEST
static bool nested_reset_ram_types(void){
 for(unsigned id=0;id<FW_CPU_COUNT;id++){
  if(!nested_win_ept_reset_ctx(&firmware_vm.nested[id]))return false;
 }
 return true;
}
static bool nested_win_ept_fill_2m(struct nested_l1_context *ctx,uint64_t base,
                                   const struct nested_ept_result *r){
 struct vmx_nested_win_ept_state st={ctx->win_ept.root_hpa,ctx->win_ept.eptp,ctx->win_ept.pages};
 const struct vmx_nested_shadow_ept_io io=nested_sept_io(ctx);
 bool ok=vmx_nested_win_ept_fill_2m(&st,&io,ctx->entry.eptp12,ctx->vmcs.physical_bits,base,r);
 ctx->win_ept.root_hpa=st.root_hpa;ctx->win_ept.eptp=st.eptp;ctx->win_ept.pages=st.pages;
 return ok;
}
#endif

static bool nested_vmcs_io_rd(void *c,uint32_t f,uint64_t *v){(void)c;return rd(f,v);}
static bool nested_vmcs_io_wr(void *c,uint32_t f,uint64_t v){(void)c;return wr(f,v);}
static bool nested_vmcs_io_batch(void *c,struct nested_vmcs_batch *b,bool w){(void)c;return nested_batch_exec(b,w);}
static void nested_vmcs_io_cr_mismatch(void *c,uint64_t cr0,uint64_t cr3,uint64_t cr4,
                                       uint64_t cur0,uint64_t cur3,uint64_t cur4){
 (void)c;
 console_sample_quiet=false;observation_deferred=false;
 log_text("NESTED.host_cr_mismatch cr0=");log_hex(cr0);log_text(" cr3=");log_hex(cr3);
 log_text(" cr4=");log_hex(cr4);log_text(" current_cr0=");log_hex(cur0);
 log_text(" current_cr3=");log_hex(cur3);log_text(" current_cr4=");log_hex(cur4);log_text("\n");
}
static struct vmx_nested_vmcs_io nested_vmcs_io(struct nested_l1_context *ctx){
 struct vmx_nested_vmcs_io io={
  .ctx=ctx,.vmcs_read=nested_vmcs_io_rd,.vmcs_write=nested_vmcs_io_wr,
  .batch_exec=nested_vmcs_io_batch,.on_cr_mismatch=nested_vmcs_io_cr_mismatch,
 };
#ifdef SYLE_WINDOWS_GUEST
 io.windows_profile=true;
 io.switchable_cr4=ctx->l1_native->extra_cr4;
 io.pmu_global_out=&ctx->l1_native->pmu.global;
#endif
 return io;
}
static bool nested_reflect_host(void){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 const struct vmx_nested_vmcs_io io=nested_vmcs_io(ctx);
 return vmx_nested_reflect_host(ctx,&io);
}
static bool nested_save_exit(void){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 const struct vmx_nested_vmcs_io io=nested_vmcs_io(ctx);
 uint32_t encodings[LVP_MAX_FIELDS];
 unsigned count=host_pool.bsp.host.plan.count;
 for(unsigned i=0;i<count&&i<LVP_MAX_FIELDS;i++)encodings[i]=host_pool.bsp.host.plan.fields[i].encoding;
 return vmx_nested_save_exit(ctx,&io,encodings,count);
}
static bool nested_event_has_len(uint64_t info){return vmx_nested_event_has_len(info);}
static bool nested_event_valid(uint64_t info){return vmx_nested_event_valid(info);}
static bool nested_reentry_event(struct nested_l1_context *ctx){
 const struct vmx_nested_vmcs_io io=nested_vmcs_io(ctx);
 return vmx_nested_reentry_event(ctx,&io);
}

#ifdef SYLE_TRACE_L2_CLOCK
/* The fixture sets R10/R11 explicitly before its userspace RDTSC. */
static struct nested_clock_trace {
 uint64_t index,owner,host_ref,host_exit_tsc,offset,guest_tsc;
 struct nested_timer_counters timer;
} nested_clock_trace[64];
static unsigned nested_clock_count;
static void nested_clock_report(void){
 for(unsigned i=0;i<nested_clock_count;i++){
  const struct nested_clock_trace *s=&nested_clock_trace[i];
  log_text("L2.CLOCK index=");log_hex(s->index);
  log_text(" owner=");log_hex(s->owner);
  log_text(" host_ref=");log_hex(s->host_ref);
  log_text(" host_exit_tsc=");log_hex(s->host_exit_tsc);
  log_text(" offset=");log_hex(s->offset);
  log_text(" guest_tsc=");log_hex(s->guest_tsc);log_text("\n");
  log_text("L2.TIMER index=");log_hex(s->index);
  log_text(" l1_expired=");log_hex(s->timer.l1_expired);
  log_text(" l1_late_ticks=");log_hex(s->timer.l1_late_ticks);
  log_text(" l1_max_late=");log_hex(s->timer.l1_max_late);
  log_text(" l1_batched=");log_hex(s->timer.l1_batched);
  log_text(" l1_accept=");log_hex(s->timer.l1_accept);
  log_text(" l1_reflect=");log_hex(s->timer.l1_reflect);
  log_text(" l2_submit=");log_hex(s->timer.l2_submit);
  log_text(" l2_deliver=");log_hex(s->timer.l2_deliver);
  log_text(" l1_vmx_expired=");log_hex(s->timer.l1_vmx_expired);log_text("\n");
 }
}
#endif
static bool nested_rdtsc_sample(void *c,uint64_t *tsc_out){
 (void)c;
 struct lhc_sample sample;
 if(!tsc_source_ready()||!clock_source.sample(clock_source.ctx,&sample)||
    !ftsc_sample(&firmware_vm.tsc,host_pool.bsp.host.vmcs.page,sample.epoch,sample.cpu,sample.tsc))return false;
 *tsc_out=sample.tsc;
 return true;
}
static bool nested_rdtsc(void){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 struct vmx_nested_rdtsc_io io={NULL,nested_vmcs_io_rd,nested_vmcs_io_wr,nested_rdtsc_sample};
 struct vmx_nested_rdtsc_result res={0};
 if(!vmx_nested_emulate_rdtsc(&ctx->vmcs,firmware_vm.tsc.origin,ctx->l1_native->gpr,&io,&res))return false;
#ifdef SYLE_TRACE_L2_CLOCK
 uint64_t tag,index;
 if((res.cs&3)==3&&vcpu_reg_read(ctx->l1_native->gpr,10,&tag)&&
    tag==UINT64_C(0x53594c45434c4b31)&&vcpu_reg_read(ctx->l1_native->gpr,11,&index)&&
    nested_clock_count<sizeof nested_clock_trace/sizeof *nested_clock_trace)
  nested_clock_trace[nested_clock_count++]=(struct nested_clock_trace){
   index,ctx-firmware_vm.nested,res.sample_tsc,ctx->l1_native->exit_tsc,res.offset,res.value,
   nested_timer_counters[ctx-firmware_vm.nested]};
#endif
 return true;
}

/* The L2 i8259 masks IRQ0, issues specific EOI 0x60 and unmasks IRQ0
 * before returning. Measure only complete, uninterrupted sequences. */
static void nested_irq0_report(void);
#ifdef SYLE_KERNEL_DEBUG_NESTED
static void fmg_debug_trace_cr0(struct nested_l1_context *,bool);
static bool nested_debug_cr0_exit(const struct nested_l1_context *ctx){
 return vmx_nested_debug_cr0_exit(ctx->entry.reason,ctx->entry.qualification,(uint32_t)ctx->l1_native->gpr[2]);
}
#endif
static bool nested_execute_slice(void);
#ifdef SYLE_GUEST_SMP
#ifdef SYLE_NESTED_VMX_TIMER
static bool nested_fw_sample_tsc(void *c,uint64_t *tsc_out){
 (void)c;
 struct lhc_sample sample;
 if(!clock_source.sample(clock_source.ctx,&sample))return false;
 *tsc_out=sample.tsc;
 return true;
}
#endif
static bool nested_preempt_ticks(const struct nested_l1_context *ctx,uint64_t *ticks){
 bool windows_profile=false,timer_enabled=false;
 uint64_t timer_deadline=0;
#ifdef SYLE_WINDOWS_GUEST
 windows_profile=true;
#endif
#ifdef SYLE_NESTED_VMX_TIMER
 timer_enabled=ctx->entry.timer_enabled;
 timer_deadline=ctx->entry.timer_deadline;
 return vmx_nested_preempt_ticks(windows_profile,timer_enabled,timer_deadline,
                                 host_pool.bsp.host.caps.timer_shift,NULL,nested_fw_sample_tsc,ticks);
#else
 (void)ctx;
 return vmx_nested_preempt_ticks(windows_profile,timer_enabled,timer_deadline,
                                 host_pool.bsp.host.caps.timer_shift,NULL,NULL,ticks);
#endif
}
#endif

#ifdef SYLE_L2_TSC_SCALING
#define L2_TSC_OFFSET (1u<<3)
#define L2_RDTSC_EXIT (1u<<12)
#define L2_TSC_SCALE (1u<<25)

/* VMCS12 TSC offset stays in 10 MHz units. Only VMCS02 gets the hardware
 * transform. A new or invalid reference epoch falls back to trapped reads. */
static uint32_t nested_tsc_sequence(struct nested_l1_context *ctx,uint64_t *offset){
 const uint32_t sequence=host_pool.reference_clock.verified_sequence;
 return vmx_nested_compute_tsc_sequence(&ctx->vmcs,sequence,m2_hv_ref_sequence_valid(sequence),
                                        host_pool.reference_clock.vmx_multiplier,
                                        host_pool.reference_clock.vmx_offset,firmware_vm.tsc.origin,
                                        host_pool.bsp.host.caps.primary,host_pool.bsp.host.caps.secondary,offset);
}

static bool nested_tsc_batch_add_cb(void *c,uint32_t field,uint64_t value){
 return nested_batch_add((struct nested_vmcs_batch*)c,field,value);
}

static bool nested_tsc_revalidate(struct nested_l1_context *ctx){
 if(!ctx->entry.tsc_sequence||m2_hv_ref_sequence_valid(ctx->entry.tsc_sequence))return true;
 struct nested_vmcs_batch batch={0};
 uint32_t plan_fields[SYLE_VMX_NESTED_MAX_FIELDS];
 uint64_t staged_fields[SYLE_VMX_NESTED_MAX_FIELDS];
 uint32_t staged_sequence=ctx->entry.tsc_sequence;
 const unsigned count=host_pool.bsp.host.plan.count;
 if(count>SYLE_VMX_NESTED_MAX_FIELDS)return false;
 for(unsigned i=0;i<count;i++){
  plan_fields[i]=host_pool.bsp.host.plan.fields[i].encoding;
  staged_fields[i]=ctx->cpu.fields[i];
 }
 if(!vmx_nested_revalidate_tsc_scaling(&staged_sequence,false,plan_fields,count,
                                       staged_fields,&batch,nested_tsc_batch_add_cb)||
    !nested_batch_exec(&batch,true))return false;
 for(unsigned i=0;i<count;i++)ctx->cpu.fields[i]=staged_fields[i];
 ctx->entry.tsc_sequence=staged_sequence;
 return true;
}
#endif

#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
static bool win_msr_list_info(unsigned id,uint64_t *guest_pa,uint64_t *host_pa);
#endif
/* Exit ownership precedes L0 emulation, independently of Guest mode/profile.
 * Secondary controls are effective only when primary bit 31 enables them.
 * Return -1 on unavailable control evidence, 1 for L1, 0 for local handling. */
static int nested_cache_intercept(struct nested_l1_context *ctx){
 if(ctx->entry.reason!=54)return 0;
 uint64_t primary;
 if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))return -1;
 return !!((primary&(UINT64_C(1)<<31))&&(ctx->entry.sec&(UINT64_C(1)<<6)));
}
static bool nested_run_entry(void){
 if(!fwm_cpp_can_enter(&firmware_vm.memory))return false;
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 if(ctx->cache.failed||ctx->cache.busy){ctx->cache.failed=true;return false;}
 ctx->entry=(__typeof__(ctx->entry)){0};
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
  ctx->irq0_cost.begin=firmware_vm.bsp.firmware_apic.reference;ctx->irq0_cost.ops_begin=ctx->irq0_cost.vmx_ops;
 }
 /* The virtual controls omit LOAD_EFER. For IA-32e entry, inherit
  * L1's guest EFER and set LME/LMA in the L0-owned VMCS02. */
 uint64_t extra_cr4=0;
#ifdef SYLE_WINDOWS_GUEST
 extra_cr4=ctx->l1_native->extra_cr4;
#endif
 const uint32_t ia32e_entry=1u<<9;
 bool long_mode=(en&ia32e_entry)!=0;
 bool unrestricted=false;
#ifdef SYLE_GUEST_SMP
 unrestricted=(secondary&128)&&(host_pool.bsp.host.caps.secondary&(UINT64_C(1)<<39));
#endif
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
     (ctx->entry.guest_cr4&~(UINT64_C(0x6d8)|FCM_PCE|extra_cr4))!=0x2020)return false;
 }else if(unrestricted){
  /* An AP enters at its SIPI vector and may run 16-bit or protected-mode
   * trampoline code before switching to IA-32e. EPT02 still owns every
   * instruction fetch and guest page-table walk. */
  if(rip>UINT32_MAX||(ctx->entry.guest_cr0&~UINT64_C(0xe005003f))||
     (ctx->entry.guest_cr4&~(UINT64_C(0x26f8)|FCM_PCE|extra_cr4))||!(ctx->entry.guest_cr4&0x2000))return false;
 }else if(rip>=4096||ctx->entry.guest_cr0!=0x80000031||ctx->entry.guest_cr4!=0x2011)return false;
 uint32_t entry_allowed=4u|ia32e_entry;
#ifdef SYLE_WINDOWS_GUEST
 secondary&=~UINT64_C(32); /* VMCS12 VPID is virtual. */
 if(ctx->l1_native->pmu_available)entry_allowed|=1u<<13;
#endif
 if((en&~entry_allowed)||secondary!=(unrestricted?130u:2u)||!nested_event_valid(event)||link!=UINT64_MAX||
    (ctx->entry.guest_cr3&4095)||(ctx->entry.guest_cr3>>ctx->vmcs.physical_bits)||
    (ctx->entry.eptp12&4095)!=0x1e||(ctx->entry.eptp12>>ctx->vmcs.physical_bits)||
    ctx->entry.entry_count||ctx->entry.exit_count||ctx->entry.store_count)return false;
 static const uint32_t host_fields[]={
  0xc00,0xc02,0xc04,0xc06,0xc08,0xc0a,0xc0c,0x4c00,0x2c00,0x2c02,
  0x6c00,0x6c02,0x6c04,0x6c06,0x6c08,0x6c0a,0x6c0c,0x6c0e,0x6c10,0x6c12,0x6c14,0x6c16};
#ifdef SYLE_WINDOWS_GUEST
 uint64_t inherited_pat;
 if(!rd(0x2804,&inherited_pat)||!win_types(inherited_pat,true))return false;
#endif
 uint64_t host_values[sizeof host_fields/sizeof *host_fields];
 bool fresh=!ctx->cpu.page,loaded=false;
 ctx->entry.stage=2;
 if(ctx->composed_source!=ctx->entry.eptp12)nested_drop_ept();
 if(fresh){
  for(unsigned i=0;i<sizeof host_fields/sizeof *host_fields;i++)
   if(!rd(host_fields[i],&host_values[i]))return false;
  uint64_t page=alloc(0);
  if(!page)return false;
  if(page==host_pool.bsp.host.vmcs.page||page==host_pool.bsp.host.cpu.page||fwm_owned_page(&firmware_vm.memory,page))fatal();
  uint32_t *region=map(0,page);
  if(!region||!wb(0,page)){if(!release(0,page))fatal();return false;}
  for(unsigned i=0;i<1024;i++)region[i]=0;
  region[0]=host_pool.bsp.host.basic&0x7fffffff;
  if(!nested_clear(page))fatal();
  ctx->cpu.page=ctx->composed_budget.vmcs=page;
 }
#ifdef SYLE_WINDOWS_GUEST
 if(!ctx->win_ept.root_hpa&&!nested_win_ept_init(ctx))goto done;
#else
 const struct nested_sparse_ops sparse_ops={nested_page_alloc,nested_page_free,nested_flush};
 if(!ctx->composed.root){
  if(!nested_ept_sparse_init(&ctx->composed,&sparse_ops,&ctx->composed_budget,host_pool.bsp.ops.physical_bits))goto done;
 }
#endif
 ctx->composed_source=ctx->entry.eptp12;
 if(!FW_SWITCH(*ctx->l1_page,ctx->cpu.page))goto done;
 loaded=true;ctx->entry.stage=3;
 if(fresh){
  for(unsigned i=0;i<sizeof host_fields/sizeof *host_fields;i++)
   if(!wr(host_fields[i],host_values[i]))goto done;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
  uint64_t mg=0,mh=0;
  if(win_msr_list_info((unsigned)(ctx-firmware_vm.nested),&mg,&mh)){
   if(!wr(0x2006,mg)||!wr(0x2008,mh)||!wr(0x200a,mg))goto done;
  }
#endif
 }
 struct nested_vmcs_batch batch={0};
#ifdef SYLE_L2_TSC_SCALING
 uint64_t tsc_offset=0;
 if(long_mode)ctx->entry.tsc_sequence=nested_tsc_sequence(ctx,&tsc_offset);
 if(ctx->entry.tsc_sequence&&ctx->cpu.tsc_multiplier!=host_pool.reference_clock.vmx_multiplier){
  if(!nested_batch_add(&batch,0x2032,host_pool.reference_clock.vmx_multiplier))goto done;
  ctx->cpu.tsc_multiplier=host_pool.reference_clock.vmx_multiplier;
 }
#endif
 for(unsigned i=0;i<host_pool.bsp.host.plan.count;i++){
  uint32_t f=host_pool.bsp.host.plan.fields[i].encoding;
  ctx->entry.field=f;
  uint64_t v=host_pool.bsp.host.plan.fields[i].value;
#ifdef SYLE_WINDOWS_GUEST
  if(f==0x401e)v&=~UINT64_C(32); /* flush L2 translations at VM transitions */
#endif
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
#if NESTED_L1_CPUS > 2
   /* Give the BSP time to send the remaining SIPIs. Once the full
    * parallel group is running, its preemption timers bound spin time. */
   bool yield_on_pause=true;
#ifdef SYLE_RUNTIME_PARALLEL
   yield_on_pause=FMP_HOST_CPUS>4&&!firmware_vm.nested[FW_CPU_COUNT-1].cpu.launched;
#endif
   if(yield_on_pause&&FW_CPU_COUNT>2&&ctx!=firmware_vm.nested&&long_mode&&
      (host_pool.bsp.host.caps.primary&(UINT64_C(1)<<62)))v|=1u<<30;
#endif
  }
  if((long_mode||unrestricted)&&(f==0x6000||f==0x6002||f==0x6004||f==0x6006))
   if(!nvmx_peek(&ctx->vmcs,f,&v))goto done;
#ifdef SYLE_WINDOWS_GUEST
  if(f==0x2804)v=inherited_pat;
#endif
  if(long_mode&&f==0x4012)v|=ia32e_entry;
  if(long_mode&&f==0x2806)v=ctx->l1_mode->efer|0x500;
  if(f==0x4016)v=(event&(1u<<31))?event:0;
  if(f==0x401a&&nested_event_has_len(event)&&
     (!nvmx_peek(&ctx->vmcs,f,&v)||!v||v>15))goto done;
  if(f==0x4018&&(event&(1u<<11))&&!nvmx_peek(&ctx->vmcs,f,&v))goto done;
#ifdef SYLE_WINDOWS_GUEST
  if(f==0x201a)v=ctx->win_ept.eptp;
#else
  if(f==0x201a)v=ctx->composed.eptp;
#endif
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
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
  {
   uint64_t mg=0,mh=0;
   if((f==0x400e||f==0x4010||f==0x4014)&&
      win_msr_list_info((unsigned)(ctx-firmware_vm.nested),&mg,&mh))
    v=LVS_MSR_COUNT;
  }
#endif
  /* Event delivery, the timer and hardware-saved MSRs may have changed
   * outside the reflected VMCS12 state. Always refresh those fields. */
  if(fresh||ctx->cpu.fields[i]!=v||f==0x482e||f==0x2804||f==0x2806||
     f==0x4016||f==0x4018||f==0x401a){
   if(!nested_batch_add(&batch,f,v))goto done;
   ctx->cpu.fields[i]=v;
  }
 }
 if(!nested_batch_exec(&batch,true))goto done;
 ctx->entry.stage=4;
 ctx->entry.long_mode=long_mode;
 ctx->entry.unrestricted=unrestricted;
#ifdef SYLE_NESTED_VMX_TIMER
 uint64_t pin,exit;
 if(!nvmx_peek(&ctx->vmcs,0x4000,&pin)||!nvmx_peek(&ctx->vmcs,0x400c,&exit)||
    (exit&(1u<<22)))goto done; /* VM-exit timer save is not advertised. */
 if(pin&(1u<<6)){
  uint64_t count;
  struct lhc_sample sample;
  if(!nvmx_peek(&ctx->vmcs,0x482e,&count)||!clock_source.sample(clock_source.ctx,&sample)||
     sample.tsc>UINT64_MAX-(count<<NESTED_TIMER_SHIFT))goto done;
  ctx->entry.timer_deadline=sample.tsc+(count<<NESTED_TIMER_SHIFT);
  ctx->entry.timer_enabled=true;
 }
#endif
#ifdef SYLE_TRACE_L2_CLOCK
 if((event&0x800007ffu)==0x800000ecu){
  ctx->entry.trace_timer_pending=true;
  nested_timer_counters[ctx-firmware_vm.nested].l2_submit++;
 }
#endif
#ifdef SYLE_WINDOWS_GUEST
 if(en&(1u<<13)){
  uint64_t guest;
  if(!nvmx_peek(&ctx->vmcs,0x2808,&guest)||!gpm_valid_global(guest))goto done;
  ctx->l1_native->pmu.global=(uint32_t)guest;
 }
#endif
#ifdef SYLE_KERNEL_DEBUG_NESTED
 if(ctx->debug_cr0_exit&&host_debug_trace_cr0())fmg_debug_trace_cr0(ctx,true);
 ctx->debug_cr0_exit=0;
#endif
 return nested_execute_slice();
done:
 if(loaded&&!FW_SWITCH(ctx->cpu.page,*ctx->l1_page))fatal();
 nested_drop_cpu();
 nested_drop_ept();
 return false;
}

#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_GUEST_SMP)
static bool nested_lapic_register(unsigned id,unsigned off,bool write,uint32_t *value);
static bool firmware_hpet_access(struct firmware_vm *vm,unsigned off,unsigned width,bool write,uint64_t value,
                                 void *context,bool (*commit)(void*,uint64_t));
static bool firmware_hpet_commit_write(void *context,uint32_t field,uint64_t value);
static bool win_ioapic_register(unsigned off,bool write,uint32_t *value);
static bool nested_win_cr8(unsigned id,bool write,uint64_t *value);
static bool nested_win_has_event(unsigned id);
static int nested_win_l2_interrupt(unsigned id,uint32_t pin,uint64_t block,
                                   uint64_t rflags,uint64_t *entry_event,
                                   bool *halted,bool *want_window);
static bool nested_win_l2_stage(unsigned id,uint64_t event);
static bool nested_sync_irq_window(struct nested_l1_context *ctx,uint64_t vmcs12_primary,bool want){
 bool enable=((vmcs12_primary&(1u<<2))!=0)||want;
 for(unsigned i=0;i<host_pool.bsp.host.plan.count;i++){
  if(host_pool.bsp.host.plan.fields[i].encoding!=0x4002)continue;
  uint64_t cur=ctx->cpu.fields[i];
  uint64_t next=enable?(cur|(1u<<2)):(cur&~UINT64_C(4));
  if(next==cur)return true;
  if(!wr(0x4002,next))return false;
  ctx->cpu.fields[i]=next;
  return true;
 }
 return false;
}
static bool nested_ram_address(uint64_t gpa,unsigned access,uint64_t *l1){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 struct nested_ept_policy policy={ctx->vmcs.physical_bits,true,true};
 struct nested_ept_result r=nested_ept_walk_memory_classified(ctx->entry.eptp12,gpa,
  access,nested_ram_page,0,&policy);
 if(r.status!=NESTED_EPT_OK||!r.leaf_resolved)return false;
 *l1=r.l1_gpa;return true;
}
struct nested_hpet_instruction {
 struct nested_l1_context *cpu;
 const struct guest_mmio_mov *mov;
 uint64_t flags,block;
 struct hpet_access_guard *guard;
};
static bool nested_hpet_commit(void *context,uint64_t value){
 struct nested_hpet_instruction *c=context;
 if(!c->mov->write&&c->mov->reg==4&&
    (!vcpu_reg_write(c->cpu->l1_native->gpr,4,value)||c->guard->failed))return false;
 if(!vmx_retire(c->flags,c->block,c->mov->next_rip,
    &c->guard->failed,&c->guard->busy,
    c->guard,firmware_hpet_commit_write)||
    !nested_reentry_event(c->cpu)||c->guard->failed)return false;
 return c->mov->write||c->mov->reg==4||vcpu_reg_write(c->cpu->l1_native->gpr,c->mov->reg,value);
}
static bool nested_device_access(struct nested_l1_context *ctx,uint64_t base){
 uint64_t cs,ar,rip,gla,flags,block,vector,ds,es,ss,regs[16];
 struct fmm_memory m={.memory=&firmware_vm.memory,.nested_ram=nested_ram_address,
  .advanced_ept_info=!!(host_pool.bsp.host.caps.ept&(UINT64_C(1)<<22))};
 if(!rd(0x0802,&cs)||(cs&3)||!rd(0x4816,&ar)||!(ar&(1u<<13))||
    !rd(0x6808,&m.cs_base)||!rd(0x680a,&ss)||!rd(0x680c,&ds)||!rd(0x6806,&es)||ss||ds||es||
    !rd(0x6800,&m.cr0)||!rd(0x6802,&m.cr3)||!rd(0x6804,&m.cr4)||!rd(0x2806,&m.efer)||
    !rd(0x4408,&vector)||(vector&(1u<<31))||!rd(0x640a,&gla)||!rd(0x681e,&rip)||
    !rd(0x6820,&flags)||(flags&(1u<<8))||!rd(0x4824,&block)||(block&~UINT64_C(0xb)))return false;
 m.cs_ar=ar;m.cs_selector=cs;
 for(unsigned i=0;i<16;i++)if(!vcpu_reg_read(ctx->l1_native->gpr,i,&regs[i]))return false;
 uint8_t bytes[15];struct guest_mmio_mov mov;
 size_t size=fmm_fetch(&m,rip,bytes);
 bool decoded=guest_mmio_mov_decode(bytes,size,rip,regs,&mov);
 if(!decoded||!fmm_nested_device_access(&m,mov.linear,mov.width,mov.write,ctx->entry.qualification,gla,ctx->entry.gpa)){
  console_sample_quiet=false;observation_deferred=false;
  log_text("NESTED.lapic_decode bytes=");log_hex(size);
  uint64_t opcode=0;
  for(unsigned i=0;i<4&&i<size;i++)opcode|=(uint64_t)bytes[i]<<(8*i);
  log_text(" opcode_le=");log_hex(opcode);log_text(" gla=");log_hex(gla);
  if(decoded){log_text(" decoded_linear=");log_hex(mov.linear);log_text(" width=");log_hex(mov.width);}
  log_text("\n");return false;
 }
 unsigned off=ctx->entry.gpa&4095;
 uint64_t value64=mov.store_value;
 if(base==UINT64_C(0xfee00000)){
  uint32_t value32=(uint32_t)value64;
  if(mov.width!=4||!nested_lapic_register(ctx-firmware_vm.nested,off,mov.write,&value32))return false;
  value64=value32;
 }else if(base==UINT64_C(0xfec00000)){
  uint32_t value32=(uint32_t)value64;
  if(mov.width!=4||!win_irq_active()||!win_ioapic_register(off,mov.write,&value32))return false;
  value64=value32;
 }else if(base==UINT64_C(0xfed00000)){
  struct nested_hpet_instruction commit={ctx,&mov,flags,block,&firmware_vm.devices.state->hpet_access};
  return firmware_hpet_access(&firmware_vm,off,mov.width,mov.write,value64,&commit,nested_hpet_commit);
 }else return false;
 if(!mov.write&&!vcpu_reg_write(ctx->l1_native->gpr,mov.reg,value64))return false;
 return (!(flags&0x10000)||wr(0x6820,flags&~UINT64_C(0x10000)))&&
        (!(block&3)||wr(0x4824,block&~UINT64_C(3)))&&
        wr(0x681e,mov.next_rip)&&nested_reentry_event(ctx);
}
#endif

struct nested_cache_effect {
 struct nested_l1_context *cpu;
 uint64_t next,flags,blocking;
 bool ordering_only,attempted;
};
static bool nested_cache_maintain(void *opaque){
 struct nested_cache_effect *c=opaque;
#ifdef SYLE_WINDOWS_GUEST
 if(c->ordering_only)return guest_cache_barrier(0);
#endif
 return cache_maintain(&c->attempted);
}
static bool nested_cache_retire(void *opaque){
 struct nested_cache_effect *c=opaque;
#ifdef SYLE_WINDOWS_GUEST
 if(c->ordering_only)return vmx_retire(c->flags,c->blocking,c->next,
     &c->cpu->cache.failed,&c->cpu->cache.busy,0,pic_write)&&nested_reentry_event(c->cpu);
#endif
 return wr(0x681e,c->next)&&wr(0x4016,0);
}
static bool nested_cache_complete(struct nested_l1_context *ctx,uint64_t next,uint64_t flags,uint64_t blocking,bool ordering_only){
 struct nested_cache_effect c={.cpu=ctx,.next=next,.flags=flags,.blocking=blocking,.ordering_only=ordering_only};
 return fwb_effect(&ctx->cache,true,&c,nested_cache_maintain,nested_cache_retire);
}

#ifdef SYLE_KERNEL_DEBUG_NESTED
static void fmg_debug_nested_exit(void);
static bool fmg_debug_read_entry(uint64_t,uint64_t *);
#endif
static bool nested_execute_slice(void){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 bool long_mode=ctx->entry.long_mode,unrestricted=ctx->entry.unrestricted,reflect=false;
 ctx->entry.suspended=false;
 uint32_t previous_resume=ctx->l1_native->resume;
 unsigned attempt=0,limit=long_mode?32768u:32u;
#ifdef SYLE_GUEST_SMP
 if(limit>256)limit=256;
#endif
 for(;attempt<limit;attempt++){
  ctx->entry.attempt=attempt;
  enum lvs_result outcome;
  bool was_prefetched=false;
#ifdef SYLE_HOST_PARALLEL
  if(ctx->entry.prefetched){
   outcome=ctx->entry.outcome;
   ctx->entry.prefetched=false;
   was_prefetched=true;
  }else
#endif
  {
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_GUEST_SMP)
   if(long_mode&&win_irq_active()){
    uint64_t pin,primary,rflags,block,entry_event;
    bool want_window=false;
    if(!nvmx_peek(&ctx->vmcs,0x4000,&pin)||!nvmx_peek(&ctx->vmcs,0x4002,&primary)||
       !rd(0x6820,&rflags)||!rd(0x4824,&block)||!rd(0x4016,&entry_event))break;
    int irq_state=nested_win_l2_interrupt(ctx-firmware_vm.nested,(uint32_t)pin,block,
                                          rflags,&entry_event,&ctx->entry.halted,&want_window);
    if(irq_state<0)break;
    if(irq_state==2){attempt=limit;break;}
    if(irq_state==1&&!nested_win_l2_stage(ctx-firmware_vm.nested,entry_event))break;
    if(!nested_sync_irq_window(ctx,primary,want_window))break;
   }
#endif
#ifdef SYLE_L2_TSC_SCALING
   if(!nested_tsc_revalidate(ctx))break;
#endif
#ifdef SYLE_GUEST_SMP
   uint64_t ticks;
   if(!nested_preempt_ticks(ctx,&ticks)||!wr(0x482e,ticks))break;
#endif
   ctx->l1_native->resume=ctx->cpu.launched;
#ifdef SYLE_HOST_PARALLEL
   outcome=fmp_nested_run(ctx,attempt==0);
#else
   outcome=firmware_run_cpu((unsigned)(ctx-firmware_vm.nested),0,ctx->l1_state,ctx->l1_ops,0,0);
#endif
   ctx->l1_native->resume=previous_resume;
  }
  if(!safe())fatal();
  if(outcome!=LVS_EXIT||ctx->l1_native->entry_status!=1){
   rd(0x4400,&ctx->entry.vm_instruction_error);break;
  }
  ctx->cpu.launched=true;
  if(!rd(0x4402,&ctx->entry.reason)||!rd(0x6400,&ctx->entry.qualification))break;
#ifdef SYLE_KERNEL_DEBUG_NESTED
  if(host_debug_trace_cr0()&&nested_debug_cr0_exit(ctx)){
   ctx->debug_cr0_exit=ctx->entry.reason+1;
   fmg_debug_trace_cr0(ctx,false);
  }
  if(host_debug_take_nested_break(ctx->entry.reason))
   host_debug_stop("L2 VM exit before dispatch",fmg_debug_nested_exit,fmg_debug_read_entry);
#endif
  ctx->entry.entered=!(ctx->entry.reason>>31);
  if(!ctx->entry.entered)break;
#ifdef SYLE_TRACE_L2_CLOCK
  if(ctx->entry.trace_timer_pending){
   uint64_t vectoring;
   if(!rd(0x4408,&vectoring))break;
   if((vectoring&0x800007ffu)!=0x800000ecu){
    nested_timer_counters[ctx-firmware_vm.nested].l2_deliver++;
    ctx->entry.trace_timer_pending=false;
   }
  }
#endif
  int cache_intercept=nested_cache_intercept(ctx);
  if(cache_intercept<0)break;
  if(cache_intercept){reflect=nested_save_exit();break;}
  if(ctx->entry.reason==29){
   uint64_t primary,regs[16],ip,fl,sz,cs;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<23)){reflect=nested_save_exit();break;}
   if(!rd(0x0802,&cs)||(cs&3)||!rd(0x681e,&ip)||!rd(0x6820,&fl)||!rd(0x440c,&sz))break;
   for(unsigned i=0;i<16;i++)if(!vcpu_reg_read(ctx->l1_native->gpr,i,&regs[i]))goto done;
   if(!fbd_apply_qualified(ctx->debug,regs,ip,fl,ctx->entry.qualification,sz,0,irq_write))break;
   unsigned reg=(ctx->entry.qualification>>8)&15;
   if((ctx->entry.qualification&16)&&reg!=4&&!vcpu_reg_write(ctx->l1_native->gpr,reg,regs[reg]))break;
   if(!wr(0x4016,0))break;
   continue;
  }
#ifdef SYLE_WINDOWS_GUEST
  if(ctx->entry.reason==15){
   uint64_t primary,cs,ip,len,count,flags;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<11)){reflect=nested_save_exit();break;}
   if(!rd(0x0802,&cs)||!rd(0x681e,&ip)||!rd(0x440c,&len)||len!=2||!rd(0x6820,&flags))break;
   if(!gpm_rdpmc(&ctx->l1_native->pmu,ctx->l1_native->pmu_available,ctx->l1_native->gpr[2],
                 cs&3,ctx->entry.guest_cr4,&count)){
    if(!wr(0x4018,0)||!wr(0x4016,0x80000b0d))break;
   }else{
    ctx->l1_native->gpr[0]=(uint32_t)count;
    ctx->l1_native->gpr[3]=count>>32;
    if(!wr(0x681e,ip+len)||!wr(0x6820,flags&~UINT64_C(0x10000))||!wr(0x4016,0))break;
   }
   continue;
  }
#endif
  if(ctx->entry.reason==16){
   uint64_t primary;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<12)){reflect=nested_save_exit();break;}
   if(!nested_rdtsc()||!wr(0x4016,0))break;
   continue;
  }
#ifdef SYLE_WINDOWS_GUEST
  if(ctx->entry.reason==54&&long_mode){
   uint64_t cs,ip,len,flags,blocking;
   if(ctx->entry.qualification||!rd(0x0802,&cs)||(cs&3)||!rd(0x681e,&ip)||
      !rd(0x440c,&len)||len!=2||ip>UINT64_MAX-len||!rd(0x6820,&flags)||
      (flags&(1u<<8))||!rd(0x4824,&blocking)||(blocking&~UINT64_C(0xb))||
      (blocking&3)==3||((blocking&1)&&!(flags&0x200)))break;
   /* Legacy ordering-only policy; device coherency is not established here. */
   if(!nested_cache_complete(ctx,ip+len,flags,blocking,true))break;
   continue;
  }
#endif
  if(ctx->entry.reason==54&&unrestricted&&!long_mode){
   uint64_t ip,len;
   if(ctx->entry.qualification||!rd(0x681e,&ip)||!rd(0x440c,&len)||len!=2||ip>UINT64_MAX-len||
      !nested_cache_complete(ctx,ip+len,0,0,false))break;
   continue;
  }
#if NESTED_L1_CPUS > 2
  if(ctx->entry.reason==40){
   uint64_t primary,len,rip,flags;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<30)){reflect=nested_save_exit();break;}
   if(!rd(0x440c,&len)||!len||len>15||!rd(0x681e,&rip)||rip>UINT64_MAX-len||
      !rd(0x6820,&flags)||!wr(0x681e,rip+len)||!wr(0x6820,flags&~UINT64_C(0x10000))||
      !nested_reentry_event(ctx))break;
   /* Yield immediately. Give peers a bounded head start when the AP
    * cannot receive L2 interrupts, as at Linux's early CPU barriers. */
   if(!(flags&0x200))ctx->pause_backoff=8;
   attempt=limit;
   break;
  }
#endif
  if(ctx->entry.reason==52){
#ifdef SYLE_GUEST_SMP
#ifdef SYLE_NESTED_VMX_TIMER
   if(ctx->entry.timer_enabled){
    struct lhc_sample sample;
    if(!clock_source.sample(clock_source.ctx,&sample))break;
    if(sample.tsc>=ctx->entry.timer_deadline){
     reflect=nested_save_exit();
#ifdef SYLE_TRACE_L2_CLOCK
     if(reflect)nested_timer_counters[ctx-firmware_vm.nested].l1_vmx_expired++;
#endif
     break;
    }
   }
#endif
   if(!nested_reentry_event(ctx))break;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_GUEST_SMP)
   if(was_prefetched&&nested_win_has_event(ctx-firmware_vm.nested))continue;
#else
   (void)was_prefetched;
#endif
   attempt=limit;
   break;
#else
   (void)was_prefetched;
   break;
#endif
  }
  if(ctx->entry.reason==7){
   uint64_t primary;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<2)){reflect=nested_save_exit();break;}
   if(!nested_reentry_event(ctx))break;
   continue;
  }
  if(ctx->entry.reason==12){
   uint64_t primary,len,rip,flags,block;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<7)){reflect=nested_save_exit();break;}
   if(!rd(0x440c,&len)||len!=1||!rd(0x681e,&rip)||rip>UINT64_MAX-1||
      !rd(0x6820,&flags)||(flags&(1u<<8))||!rd(0x4824,&block)||(block&~UINT64_C(0xb))||
      ((flags&0x10000)&&!wr(0x6820,flags&~UINT64_C(0x10000)))||
      ((block&3)&&!wr(0x4824,block&~UINT64_C(3)))||
      !wr(0x681e,rip+1)||!nested_reentry_event(ctx))break;
   ctx->entry.halted=true;
   ctx->entry.halt_if=(flags&0x200)!=0;
   attempt=limit;
   break;
  }
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_GUEST_SMP)
  if(ctx->entry.reason==28&&long_mode&&(ctx->entry.qualification&15)==8&&win_irq_active()){
   uint64_t primary,cs,ip,len,flags,block,value=0;
   unsigned access=(ctx->entry.qualification>>4)&3,reg=(ctx->entry.qualification>>8)&15;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if((primary&(1u<<(access?20:19)))||
      (rd(0x6820,&flags)&&(flags&(1u<<8)))){reflect=nested_save_exit();break;}
   if((ctx->entry.qualification&~UINT64_C(0xf3f))||access>1||!rd(0x0802,&cs)||(cs&3)||
      !rd(0x681e,&ip)||!rd(0x440c,&len)||!len||len>15||ip>UINT64_MAX-len||
      !rd(0x6820,&flags)||!rd(0x4824,&block)||(block&~UINT64_C(0xb)))break;
   if(access==0){
    if(!vcpu_reg_read(ctx->l1_native->gpr,reg,&value))break;
    if(value>15){if(!wr(0x4018,0)||!wr(0x4016,0x80000b0d))break;continue;}
    if(!nested_win_cr8(ctx-firmware_vm.nested,true,&value))break;
   }else{
    if(!nested_win_cr8(ctx-firmware_vm.nested,false,&value)||
       !vcpu_reg_write(ctx->l1_native->gpr,reg,value))break;
   }
   if(((flags&0x10000)&&!wr(0x6820,flags&~UINT64_C(0x10000)))||
      ((block&3)&&!wr(0x4824,block&~UINT64_C(3)))||
      !wr(0x681e,ip+len)||!nested_reentry_event(ctx))break;
   continue;
  }
#endif
  if(ctx->entry.reason!=48){
   if(ctx->entry.reason==18||ctx->entry.reason==30||ctx->entry.reason==10||
      ctx->entry.reason==55||ctx->entry.reason==14||ctx->entry.reason==28||ctx->entry.reason==31||ctx->entry.reason==32)reflect=nested_save_exit();
   if(ctx->entry.reason==0){
    uint64_t info,bitmap;
    if(rd(0x4404,&info)&&(info&0x800007ffu)==0x8000030du&&
       nvmx_peek(&ctx->vmcs,0x4004,&bitmap)&&(bitmap&(1u<<13)))reflect=nested_save_exit();
   }
   break;
  }
  if(!rd(0x2400,&ctx->entry.gpa))break;
  struct nested_ept_policy policy={ctx->vmcs.physical_bits,false,false};
#ifdef SYLE_WINDOWS_GUEST
  /* Split L1 large leaves into independently validated 4K EPT02 mappings. */
  policy.allow_2m=true;policy.allow_1g=true;
#endif
  uint64_t base=ctx->entry.gpa&~UINT64_C(4095);
  struct nested_ept_result resolved=nested_ept_walk_memory_classified(ctx->entry.eptp12,base,
    1,nested_ram_page,0,&policy);
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_GUEST_SMP)
  /* EPT12 reached a device leaf. Never give EPT02 a host device page. */
  if(resolved.status==NESTED_EPT_L0_BACKING_DENIED&&resolved.leaf_resolved&&
     (resolved.l1_gpa==UINT64_C(0xfee00000)||resolved.l1_gpa==UINT64_C(0xfed00000)||
      resolved.l1_gpa==UINT64_C(0xfec00000))){
   unsigned access=ctx->entry.qualification&7;
   if((access&resolved.effective12)!=access)resolved.status=NESTED_EPT_L1_DENIED;
   else if((access==1||access==2)&&nested_device_access(ctx,resolved.l1_gpa))continue;
  }
#endif
  resolved=nested_sparse_walk_access(resolved,ctx->entry.qualification&7);
  ctx->entry.walk_status=resolved.status;
  if(resolved.status==NESTED_EPT_MISCONFIG){
   /* KVM encodes MMIO in deliberately misconfigured EPT12 entries. */
   ctx->entry.reason=49;ctx->entry.qualification=0;
   reflect=nested_save_exit();break;
  }
  if(resolved.status==NESTED_EPT_L1_DENIED){
   ctx->entry.qualification=(ctx->entry.qualification&0x187)|((uint64_t)resolved.effective12<<3);
   reflect=nested_save_exit();break;
  }
  if(resolved.status!=NESTED_EPT_OK)break;
#ifdef SYLE_WINDOWS_GUEST
  if(!nested_win_ept_fill_2m(ctx,base,&resolved)){
   console_sample_quiet=false;observation_deferred=false;
   log_text("NESTED.fill l1_gpa=");log_hex(resolved.l1_gpa);log_text(" leaf_type=");log_hex(resolved.leaf_type);
   log_text(" ignore_pat=");log_hex(resolved.ignore_pat);log_text(" walk_type=");log_hex(resolved.walk_type);
   log_text(" perms12=");log_hex(resolved.effective12);log_text(" perms02=");log_hex(resolved.effective02);
   log_text("\n");break;
  }
#else
  /* Keep the composed EPT bounded as the guest touches fresh pages. */
  if(ctx->composed_budget.pages>502&&!nested_ept_sparse_reset(&ctx->composed))break;
  ctx->entry.fill_status=nested_ept_sparse_fill(&ctx->composed,base,&resolved);
  if(ctx->entry.fill_status==NESTED_SPARSE_EXISTS){
   /* L1 can relax a cached read-only SPTE without an explicit flush. */
   if(!nested_ept_sparse_reset(&ctx->composed))break;
   ctx->entry.fill_status=nested_ept_sparse_fill(&ctx->composed,base,&resolved);
  }
  if(ctx->entry.fill_status!=NESTED_SPARSE_OK){
   console_sample_quiet=false;observation_deferred=false;
   log_text("NESTED.fill l1_gpa=");log_hex(resolved.l1_gpa);log_text(" leaf_type=");log_hex(resolved.leaf_type);
   log_text(" ignore_pat=");log_hex(resolved.ignore_pat);log_text(" walk_type=");log_hex(resolved.walk_type);
   log_text(" perms12=");log_hex(resolved.effective12);log_text(" perms02=");log_hex(resolved.effective02);
   log_text("\n");break;
  }
#endif
  if(!nested_reentry_event(ctx))break;
 }
#ifdef SYLE_GUEST_SMP
 if(attempt==limit){
   uint64_t pin,exit;
   uint8_t vector;
   if(nvmx_peek(&ctx->vmcs,0x4000,&pin)&&(pin&1)&&
      nvmx_peek(&ctx->vmcs,0x400c,&exit)&&(exit&(1u<<15))&&
      nested_l1_irq_poll(&vector)){
    /* ACK-on-exit consumes the selected L1 LAPIC interrupt. Report its
     * real vector to KVM after committing the saved L2 state. */
    ctx->entry.reason=1;
    ctx->entry.interrupt_vector=vector;
    reflect=nested_save_exit()&&nested_l1_irq_accept(vector);
    goto done;
   }
   /* L0's timer expires while L2 owns the register bank. Keep VMCS02
    * parked and switch the other L1 CPU in. The virtual KVM entry only
    * completes when a real L2 exit is reflected to the owning L1 CPU. */
   ctx->entry.suspended=true;
   if(!FW_SWITCH(ctx->cpu.page,*ctx->l1_page))fatal();
   return true;
 }
#endif
done:
 if(reflect&&ctx->irq0_cost.pending&&ctx->entry.reason==30){
  uint64_t q=ctx->entry.qualification;
  if((q&0xffff003f)==0x00200000&&(uint8_t)ctx->l1_native->gpr[0]==0x60)ctx->irq0_cost.eoi=true;
  if(ctx->irq0_cost.eoi&&(q&0xffff003f)==0x00210000&&!(ctx->l1_native->gpr[0]&1)){
   uint64_t ticks=firmware_vm.bsp.firmware_apic.reference-ctx->irq0_cost.begin;
   ctx->irq0_cost.pending=false;ctx->irq0_cost.elapsed+=ticks;ctx->irq0_cost.samples++;
   ctx->irq0_cost.ops_total+=ctx->irq0_cost.vmx_ops-ctx->irq0_cost.ops_begin;
   if(ticks>=40000)ctx->irq0_cost.over_period++;
   if(ctx->irq0_cost.samples==256||ctx->irq0_cost.samples==1024)nested_irq0_report();
  }
 }
 if(!reflect)rd(0x681e,&ctx->entry.exit_rip);
 if(!FW_SWITCH(ctx->cpu.page,*ctx->l1_page))fatal();
 if(reflect)reflect=nested_reflect_host();
 if(!reflect){nested_drop_cpu();nested_drop_ept();}
 return reflect;
}

#ifdef SYLE_GUEST_SMP
static bool nested_resume_slice(void){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 if(ctx->cache.failed||ctx->cache.busy){ctx->cache.failed=true;return false;}
 if(!ctx->entry.suspended||!FW_SWITCH(*ctx->l1_page,ctx->cpu.page))return false;
 return nested_execute_slice();
}
#endif
