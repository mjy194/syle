#ifndef SYLE_HV_RUNTIME_NESTED_PLATFORM_HPP
#define SYLE_HV_RUNTIME_NESTED_PLATFORM_HPP

/* Nested VMX platform callback wiring into hvpp/vm/nested/orchestrator. */

#ifdef SYLE_NESTED_VMX
#ifdef SYLE_GUEST_SMP
static bool nested_l1_irq_poll(uint8_t *vector);
static bool nested_l1_irq_accept(uint8_t vector);
#endif
#include "../../hvpp/hv/vmx/nested/nested_vmx.h"
#include "../../hvpp/hv/vmx/nested/vmx_nested_engine.h"
#include "../../hvpp/hv/vmx/nested/vmx_nested_insn.h"
#ifdef SYLE_NESTED_VMX_TIMER
#define NESTED_TIMER_SHIFT SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT /* L1 sees a 10 MHz TSC. */
#endif
#include "../../hvpp/hv/vmx/nested/vmx_nested_glue.h"
static struct syle_vm_nested_config nested_config(void);
#include "../../hvpp/hv/vmx/nested/vmx_nested_runtime.h"
/* Each L1 CPU owns its VMCS02 and the EPT composed for its active EPTP12.
 * VMCS12 host fields and guest MSR-list addresses stay virtual. */
#include "../../hvpp/hv/vmx/nested/vmx_nested_vmcs_state.h"
#include "../../hvpp/hv/vmx/nested/vmx_nested_shadow_ept.h"
static bool nested_batch_exec(struct nested_vmcs_batch *b,bool write){
#ifdef SYLE_HOST_PARALLEL
 if(fmp_owner(firmware_vm.nested_current-firmware_vm.nested))return syle_hv_vmcs_batch(b,write);
#endif
 for(unsigned i=0;i<b->count;i++)
  if(write?!wr(b->entry[i].field,b->entry[i].value):!rd(b->entry[i].field,&b->entry[i].value))return false;
 return true;
}
#ifndef SYLE_WINDOWS_GUEST
static bool nested_page_alloc(void *ctx,struct nested_sparse_page *out){
 auto *budget=static_cast<struct nested_page_budget *>(ctx);
 if(budget->pages>=512)return false;
 uint64_t p=alloc(0);if(!p)return false;
 if(p==budget->vmcs||p==host_pool.bsp.host.cpu.page||p==host_pool.bsp.host.vmcs.page||fwm_owned_page(firmware_vm.memory,p))fatal();
 void *v=map(0,p);
 if(!v||!wb(0,p)){if(!release(0,p))fatal();return false;}
 *out=(struct nested_sparse_page){p,v};budget->pages++;return true;
}
static void nested_page_free(void *ctx,struct nested_sparse_page page){
 auto *budget=static_cast<struct nested_page_budget *>(ctx);
 if(!budget->pages||!release(0,page.hpa))fatal();
 budget->pages--;
}
#endif
static bool nested_flush(void *ctx,uint64_t eptp){
 #ifdef SYLE_HOST_PARALLEL
 const struct nested_l1_context *owner=reinterpret_cast<const struct nested_l1_context *>((const char*)ctx-
                                                    offsetof(struct nested_l1_context,composed_budget));
 return syle_hv_invept((unsigned)(owner-firmware_vm.nested),eptp);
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
static struct vmx_nested_glue nested_glue(void);

static void *nested_ram_map(void *ctx,uint64_t page){(void)ctx;return map(0,page);}
static bool nested_ram_owned(void *ctx,uint64_t page){return fwm_owned_page(static_cast<const struct firmware_memory *>(ctx),page);}
static bool nested_ram_page(void *ctx,uint64_t gpa,uint8_t access,uint64_t *hpa,
                            const uint64_t **view,uint8_t *perms){
 (void)ctx;(void)access;
 if((gpa&4095)||!fwm_ram_range(gpa,4096))return false;
 unsigned page=fwm_ram_index(gpa);
 unsigned pd=gpa<FWL_TOP?2:FWM_FLASH_TABLE_START+2+((gpa-FWL_TOP)>>30);
 struct vmx_nested_ept01_page backing{};
 backing.ctx=firmware_vm.memory;
 backing.tables[0]=firmware_vm.memory->tables[0];backing.tables[1]=firmware_vm.memory->tables[1];
 backing.tables[2]=firmware_vm.memory->tables[pd];backing.tables[3]=firmware_vm.memory->tables[4+(page>>9)];
 backing.ram=firmware_vm.memory->ram[page];
 backing.indices[0]=0;backing.indices[1]=(unsigned)(gpa>>30);backing.indices[2]=(unsigned)((gpa>>21)&511);backing.indices[3]=page&511;
 backing.map_page=nested_ram_map;
 backing.owns_page=nested_ram_owned;
 return vmx_nested_glue_ram_page(&backing,hpa,view,perms);
}

#ifdef SYLE_WINDOWS_GUEST
static bool nested_reset_ram_types(void){
 const struct syle_vm_nested_config cfg=nested_config();
 return syle_vm_nested_reset_shadow_all(&cfg);
}
#endif

#ifdef SYLE_TRACE_L2_CLOCK
/* The fixture sets R10/R11 explicitly before its userspace RDTSC. */
static struct syle_vm_nested_clock_trace_log nested_clock_log;
static void nested_clock_report(void){
 for(unsigned i=0;i<nested_clock_log.count;i++){
  const struct syle_vm_nested_clock_trace_entry *s=&nested_clock_log.entries[i];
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
#ifdef SYLE_TRACE_L2_CLOCK
static void nested_trace_rdtsc(struct nested_l1_context *ctx,const struct vmx_nested_rdtsc_result *res){
 syle_vm_nested_trace_rdtsc(&nested_clock_log,(uint64_t)(ctx-firmware_vm.nested),ctx->l1_native->gpr,ctx->l1_native->exit_tsc,res,nested_timer_counters,vcpu_reg_read);
}
static void nested_trace_timer(struct nested_l1_context *ctx,unsigned event){
 syle_vm_nested_trace_timer(&nested_timer_counters[ctx-firmware_vm.nested],event);
}
#endif
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
static bool win_msr_list_info(unsigned id,uint64_t *guest_pa,uint64_t *host_pa);
#endif
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_GUEST_SMP)
static bool nested_lapic_register(unsigned id,unsigned off,bool write,uint32_t *value);
static struct syle_hpet_clock_io firmware_hpet_clock(const struct firmware_vm *vm);
static bool pic_write(void *c,uint32_t field,uint64_t value);
static bool nested_win_cr8(unsigned id,bool write,uint64_t *value);
static bool nested_win_has_event(unsigned id);
static int nested_win_l2_interrupt(unsigned id,uint32_t pin,uint64_t block,
                                   uint64_t rflags,uint64_t *entry_event,
                                   bool *halted,bool *want_window);
static bool nested_win_l2_stage(unsigned id,uint64_t event);

static bool nested_ram_address(uint64_t gpa,unsigned access,uint64_t *l1){
 return vmx_nested_glue_ram_address(firmware_vm.nested_current,gpa,access,nested_ram_page,0,l1);
}
#include "../../hvpp/vm/hpet_runtime.h"
static bool nested_hpet_reentry(void *context){
 const struct syle_vm_nested_config cfg=nested_config();
 return syle_vm_nested_reentry_event(&cfg,static_cast<struct nested_l1_context *>(context));
}
struct nested_dev_ctx { struct nested_l1_context *l1; struct guest_mmio_mov mov; };
static bool nested_dev_decode_cb(void *c,const struct vmx_nested_device_state *state,
                                 uint64_t qual,uint64_t gpa,uint8_t bytes_out[15],size_t *size_out,
                                 bool *decoded_out,uint64_t *linear_out,uint64_t *next_rip_out,
                                 unsigned *width_out,bool *write_out,unsigned *reg_out,uint64_t *store_out){
 struct nested_dev_ctx *dc=(struct nested_dev_ctx*)c;
 struct fmm_memory m{};
 m.memory=firmware_vm.memory;m.nested_ram=nested_ram_address;
 m.advanced_ept_info=!!(host_pool.bsp.host.caps.ept&(UINT64_C(1)<<22));
 m.cs_base=state->cs_base;m.cs_ar=state->ar;m.cs_selector=state->cs;m.cr0=state->cr0;
 m.cr3=state->cr3;m.cr4=state->cr4;m.efer=state->efer;
 *size_out=fmm_fetch(&m,state->rip,bytes_out);
 *decoded_out=guest_mmio_mov_decode(bytes_out,*size_out,state->rip,state->regs,&dc->mov);
 if(*decoded_out){
  *linear_out=dc->mov.linear;*next_rip_out=dc->mov.next_rip;*width_out=dc->mov.width;
  *write_out=dc->mov.write;*reg_out=dc->mov.reg;*store_out=dc->mov.store_value;
 }
 return *decoded_out&&fmm_nested_device_access(&m,dc->mov.linear,dc->mov.width,dc->mov.write,qual,state->gla,gpa);
}
static void nested_dev_fail_cb(void *c,size_t size,uint64_t opcode,uint64_t gla,
                               bool decoded,uint64_t linear,unsigned width){
 (void)c;syle_diag_direct();
 log_text("NESTED.lapic_decode bytes=");log_hex(size);
 log_text(" opcode_le=");log_hex(opcode);log_text(" gla=");log_hex(gla);
 if(decoded){log_text(" decoded_linear=");log_hex(linear);log_text(" width=");log_hex(width);}
 log_text("\n");
}
static bool nested_dev_lapic_cb(void *c,unsigned off,bool write,uint32_t *val){
 struct nested_dev_ctx *dc=(struct nested_dev_ctx*)c;
 return nested_lapic_register((unsigned)(dc->l1-firmware_vm.nested),off,write,val);
}
static bool nested_dev_ioapic_cb(void *c,unsigned off,bool write,uint32_t *val){
 (void)c;return win_irq_active()&&syle_bus_ioapic(&firmware_vm.devices->state->ioapic,syle_girq_ioapic_register,off,4,write,val);
}
static bool nested_dev_hpet_cb(void *c,const struct vmx_nested_device_state *state,
                               unsigned off,unsigned width,bool write,uint64_t val64){
 struct nested_dev_ctx *dc=(struct nested_dev_ctx*)c;
 struct syle_hpet_nested_commit commit={&dc->mov,state->flags,state->block,dc->l1->l1_native->gpr,
  &firmware_vm.devices->state->hpet_access,0,pic_write,dc->l1,nested_hpet_reentry};
 const struct syle_hpet_clock_io clock=firmware_hpet_clock(&firmware_vm);
 return syle_bus_hpet_timed(firmware_vm.devices->state,&clock,off,width,write,val64,&commit,syle_hpet_commit_nested);
}
static bool nested_device_access(struct nested_l1_context *ctx,uint64_t base){
 const struct vmx_nested_glue g=nested_glue();
 struct nested_dev_ctx dc{};
 dc.l1=ctx;
 struct vmx_nested_device_access_ops ops{};
 ops.ctx=&dc;
 ops.decode_validate=nested_dev_decode_cb;
 ops.log_decode_fail=nested_dev_fail_cb;
 ops.access_lapic=nested_dev_lapic_cb;
 ops.access_ioapic=nested_dev_ioapic_cb;
 ops.access_hpet=nested_dev_hpet_cb;
 return vmx_nested_glue_device_access(&g,ctx,base,&ops);
}
#endif


static bool nested_page_owned(uint64_t p){return fwm_owned_page(firmware_vm.memory,p);}
static bool nested_vmcs_switch(uint64_t from,uint64_t to){return FW_SWITCH(from,to);}
static bool nested_can_enter(void){return fw_memory_can_enter();}
static bool nested_debug_apply(struct nested_l1_context *ctx,uint64_t *regs,uint64_t ip,
                              uint64_t flags,uint64_t qual,uint64_t len){
 return fbd_apply_qualified(ctx->debug,regs,ip,flags,qual,len,0,irq_write);
}
static enum lvs_result nested_native_enter(struct nested_l1_context *ctx,bool first){
#ifdef SYLE_HOST_PARALLEL
 return fmp_nested_run(ctx,first);
#else
 (void)first;
 return firmware_run_cpu((unsigned)(ctx-firmware_vm.nested),0,ctx->l1_state,ctx->l1_ops,0,0);
#endif
}
#ifdef SYLE_WINDOWS_GUEST
static bool nested_pat_valid(uint64_t pat){return win_types(pat,true);}
static bool nested_ordering_barrier(void){return syle_vmem_cache_barrier(0);}
static bool nested_pmu_rdpmc(struct nested_l1_context *ctx,unsigned cpl,uint64_t *value){
 return gpm_rdpmc(&ctx->l1_native->pmu,ctx->l1_native->pmu_available,ctx->l1_native->gpr[2],
                  cpl,ctx->entry.guest_cr4,value);
}
#endif
#ifdef SYLE_KERNEL_DEBUG_NESTED
static void fmg_debug_trace_cr0(struct nested_l1_context *,bool);
static void fmg_debug_nested_exit(void);
static bool fmg_debug_read_entry(uint64_t,uint64_t *);
static void nested_debug_entry(struct nested_l1_context *ctx){
 if(ctx->debug_cr0_exit&&host_debug_trace_cr0())fmg_debug_trace_cr0(ctx,true);
 ctx->debug_cr0_exit=0;
}
static void nested_debug_exit(struct nested_l1_context *ctx){
 if(host_debug_trace_cr0()&&
    vmx_nested_debug_cr0_exit(ctx->entry.reason,ctx->entry.qualification,(uint32_t)ctx->l1_native->gpr[2])){
  ctx->debug_cr0_exit=ctx->entry.reason+1;
  fmg_debug_trace_cr0(ctx,false);
 }
 if(host_debug_take_nested_break(ctx->entry.reason))
  host_debug_stop("L2 VM exit before dispatch",fmg_debug_nested_exit,fmg_debug_read_entry);
}
#endif
#ifdef SYLE_NESTED_VMX_TIMER
static bool nested_clock_sample(void *unused,uint64_t *out){
 (void)unused;
 struct lhc_sample sample;
 if(!clock_source.sample(clock_source.ctx,&sample))return false;
 *out=sample.tsc;
 return true;
}
#endif
#ifdef SYLE_L2_TSC_SCALING
static uint32_t nested_tsc_parameters(uint64_t *multiplier,uint64_t *offset){
 const uint32_t sequence=host_pool.reference_clock.verified_sequence;
 *multiplier=host_pool.reference_clock.vmx_multiplier;
 *offset=host_pool.reference_clock.vmx_offset;
 return sequence;
}
#endif
static void nested_irq0_report(void);
static constexpr struct vmx_nested_glue_io make_nested_glue_io() noexcept {
 struct vmx_nested_glue_io r{};

 r.rd=rd;
 r.wr=wr;
 r.batch=nested_batch_exec;
 r.alloc_page=alloc;
 r.map_page=map;
 r.writeback_page=wb;
 r.release_page=release;
 r.owns_page=nested_page_owned;
 r.clear_vmcs=nested_clear;
 r.switch_vmcs=nested_vmcs_switch;
 r.can_enter=nested_can_enter;
 r.host_safe=safe;
 r.fatal=fatal;
 r.enter=nested_native_enter;
 r.rdtsc_sample=nested_rdtsc_sample;
#ifdef SYLE_NESTED_VMX_TIMER
 r.clock_sample=nested_clock_sample;
#endif
#ifdef SYLE_L2_TSC_SCALING
 r.tsc_parameters=nested_tsc_parameters;
 r.sequence_valid=m2_hv_ref_sequence_valid;
#endif
#ifdef SYLE_TRACE_L2_CLOCK
 r.clock_trace=nested_trace_rdtsc;
 r.timer_trace=nested_trace_timer;
#endif
 r.read_reg=vcpu_reg_read;
 r.write_reg=vcpu_reg_write;
 r.debug_apply=nested_debug_apply;
#ifdef SYLE_KERNEL_DEBUG_NESTED
 r.debug_entry=nested_debug_entry;
 r.debug_exit=nested_debug_exit;
#endif
#ifdef SYLE_WINDOWS_GUEST
 r.pmu_rdpmc=nested_pmu_rdpmc;
 r.pat_valid=nested_pat_valid;
#ifdef SYLE_HOST_PARALLEL
 r.msr_list=win_msr_list_info;
#endif
#ifdef SYLE_GUEST_SMP
 r.irq_active=win_irq_active;
 r.l2_interrupt=nested_win_l2_interrupt;
 r.l2_stage=nested_win_l2_stage;
 r.has_event=nested_win_has_event;
 r.cr8=nested_win_cr8;
#endif
#endif
#ifdef SYLE_GUEST_SMP
 r.l1_irq_poll=nested_l1_irq_poll;
 r.l1_irq_accept=nested_l1_irq_accept;
#endif
 r.irq0_report=nested_irq0_report;
#ifdef SYLE_WINDOWS_GUEST
 r.ordering_barrier=nested_ordering_barrier;
#endif
 r.cache_maintain=cache_maintain;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_GUEST_SMP)
 r.device_access=nested_device_access;
#endif
 r.ram_page=nested_ram_page;
#ifdef SYLE_WINDOWS_GUEST
 r.sparse={0,0,nested_flush};
#else
 r.sparse={nested_page_alloc,nested_page_free,nested_flush};
#endif
 return r;
}
constinit static const struct vmx_nested_glue_io nested_glue_io = make_nested_glue_io();
static_assert(16+sizeof firmware_vm.nested_current->vmcs.fields<=4096,"cleared VMCS12 fits one page");
static bool nested_fw_vmcs_rd(void *c,uint32_t f,uint64_t *v){(void)c;return rd(f,v);}
static bool nested_fw_vmcs_wr(void *c,uint32_t f,uint64_t v){(void)c;return wr(f,v);}
static bool nested_fw_gpr_rd(void *c,unsigned r,uint64_t *v){(void)c;return vcpu_reg_read(firmware_vm.nested_current->l1_native->gpr,r,v);}
static bool nested_fw_gpr_wr(void *c,unsigned r,uint64_t v){(void)c;return vcpu_reg_write(firmware_vm.nested_current->l1_native->gpr,r,v);}
static bool nested_fw_cs_id(void *c,uint64_t cs,uint64_t ar){(void)c;return disk_cs_identity(cs,ar);}
static size_t nested_fw_fetch(void *c,uint64_t rip,uint8_t out[15]){(void)c;return io_instruction_fetch(rip,out);}
static bool nested_fw_xlat(void *c,uint64_t ea,bool w,uint64_t *gpa){
 (void)c;
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 struct fmm_memory m{};
 m.memory=firmware_vm.memory;m.cr0=ctx->l1_mode->cr0;m.cr3=ctx->l1_mode->cr3;
 m.cr4=ctx->l1_mode->cr4;m.efer=ctx->l1_mode->efer;
 uint64_t ar,cs;
 if(!rd(0x4816,&ar)||!rd(0x0802,&cs)||!rd(0x6808,&m.cs_base))return false;
 m.cs_ar=ar;m.cs_selector=cs;
 return fmm_translate(&m,ea,w?FMM_WRITE:FMM_READ,gpa);
}
static bool nested_fw_ram_range(void *c,uint64_t gpa,size_t len){(void)c;return fwm_ram_range(gpa,len);}
static bool nested_fw_read_ram(void *c,uint64_t gpa,void *out,size_t len){(void)c;return fwm_read_ram(firmware_vm.memory,gpa,out,len);}
static bool nested_fw_write_ram(void *c,uint64_t gpa,const void *src,size_t len){(void)c;return fwm_write_ram(firmware_vm.memory,gpa,src,len);}
static struct syle_vm_nested_config nested_config(void){
 const struct syle_mach_profile *profile=syle_mach_active_profile();
 struct syle_vm_nested_config _ret{};
 _ret.glue_io=&nested_glue_io;
 _ret.cpus=firmware_vm.nested;
 _ret.current=&firmware_vm.nested_current;
 _ret.plan=&host_pool.bsp.host.plan;
 _ret.reference=&firmware_vm.bsp.firmware_apic.reference;
 _ret.tsc_origin=firmware_vm.tsc.origin;
 _ret.vmxon_page=host_pool.bsp.host.cpu.page;
 _ret.host_vmcs=host_pool.bsp.host.vmcs.page;
 _ret.vmx_basic=host_pool.bsp.host.basic;
 _ret.primary_caps=host_pool.bsp.host.caps.primary;
 _ret.secondary_caps=host_pool.bsp.host.caps.secondary;
 _ret.extra_cr4_mask=FCM_PCE;
#ifdef SYLE_WINDOWS_GUEST
 _ret.extra_cr4=firmware_vm.bsp.native.extra_cr4;
 _ret.pmu_available=firmware_vm.bsp.native.pmu_available;
#endif
 _ret.cpu_count=FW_CPU_COUNT;
 _ret.physical_bits=host_pool.bsp.ops.physical_bits;
 _ret.timer_shift=host_pool.bsp.host.caps.timer_shift;
#ifdef SYLE_NESTED_VMX_TIMER
 _ret.cap_timer_shift=NESTED_TIMER_SHIFT;
 _ret.virtual_timer=true;
#endif
 _ret.enabled=firmware_vm.nested_enabled;
 _ret.smp=profile->guest_smp;
 _ret.extended_caps=profile->win_guest_policy;
 _ret.shadow_large=profile->win_guest_policy;
 _ret.virtual_vpid=profile->win_guest_policy;
 _ret.switched_pmu=profile->win_guest_policy;
 _ret.ordering_cache=profile->win_guest_policy;
#if NESTED_L1_CPUS > 2
#ifdef SYLE_RUNTIME_PARALLEL
 _ret.yield_on_pause=FMP_HOST_CPUS>4&&FW_CPU_COUNT>2&&!firmware_vm.nested[FW_CPU_COUNT-1].cpu.launched;
#else
 _ret.yield_on_pause=true;
#endif
#endif
 _ret.l1_pic_active=firmware_vm.bsp.legacy_pic.active;
 _ret.insn_ctx=&firmware_vm;
 _ret.vmcs_read=nested_fw_vmcs_rd;
 _ret.vmcs_write=nested_fw_vmcs_wr;
 _ret.gpr_read=nested_fw_gpr_rd;
 _ret.gpr_write=nested_fw_gpr_wr;
 _ret.cs_identity=nested_fw_cs_id;
 _ret.fetch_insn=nested_fw_fetch;
 _ret.translate_gva=nested_fw_xlat;
 _ret.ram_range=nested_fw_ram_range;
 _ret.read_ram=nested_fw_read_ram;
 _ret.write_ram=nested_fw_write_ram;
 static void *nested_hv_cpus[FW_CPU_CAPACITY]{};
 const unsigned count=static_cast<unsigned>(FW_CPU_COUNT)<FW_CPU_CAPACITY?static_cast<unsigned>(FW_CPU_COUNT):FW_CPU_CAPACITY;
 for(unsigned i=0;i<count;++i){
  nested_hv_cpus[i]=syle_vmm_cpu_hvcpu(firmware_vm.vmm_owner,i);
 }
 _ret.hv_cpus=nested_hv_cpus;
 return _ret;
}
[[maybe_unused]] static struct vmx_nested_glue nested_glue(void){
 const struct syle_vm_nested_config cfg=nested_config();
 return syle_vm_nested_build_glue(&cfg);
}
static bool nested_read_msr(uint64_t g[15],uint64_t rip,unsigned len){
 return syle_vm_nested_read_msr(&firmware_vm.nested_ops,g,rip,len,wr);
}
static void nested_drop_all(bool keep_suspended){
 const struct syle_vm_nested_config cfg=nested_config();
 syle_vm_nested_drop_all(&cfg,keep_suspended);
}
static struct syle_vm_nested_config nested_snapshot_cb(void *c){(void)c;return nested_config();}
static struct syle_vm_nested_binding nested_binding={.cb_ctx=NULL,.snapshot=nested_snapshot_cb};
static bool nested_firmware_bind_ops(struct vmx_nested_engine *engine,struct syle_nested_ops *ops){
 return syle_vm_nested_bind_ops(engine,&nested_binding,syle_mach_active_profile()->guest_smp,ops);
}

#endif

#endif /* SYLE_HV_RUNTIME_NESTED_PLATFORM_HPP */
