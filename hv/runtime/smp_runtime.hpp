#ifndef SYLE_HV_RUNTIME_SMP_RUNTIME_HPP
#define SYLE_HV_RUNTIME_SMP_RUNTIME_HPP

/* Host SMP startup, AP exit adapters, and parallel burst/group lane scheduling. */

#include "../../hvpp/hv/hvcpu.hpp"

#ifdef SYLE_GUEST_SMP
/* APs start on guest SIPI. Each has its own VMCS and LAPIC. */
static_assert(FW_CPU_CAPACITY>1 && FW_CPU_CAPACITY<=FFC_MAX_CPUS,"L1 CPU capacity");

/* The BSP coordinator selects the AP whose exit it is servicing. */
#define firmware_ap firmware_vm.aps[firmware_vm.selected_ap-1]

#ifdef SYLE_TRACE_L1_LATENCY
#include "../../hvpp/vm/l1_latency_monitor.h"
static struct l1_latency l1_latency[FW_CPU_CAPACITY];
static void l1_latency_slot(unsigned id,bool entering,bool runnable,uint64_t now){
 syle_l1_latency_slot(&l1_latency[id],entering,runnable,now);
}
static bool l1_latency_cpuid(unsigned id,uint32_t leaf,uint32_t sub,struct fcp_result *r){
 if(leaf!=SYLE_L1_LATENCY_CPUID||(sub!=1&&sub!=2)||!firmware_vm.smp.handoff)return false;
 struct lhc_sample sample;
 if(!clock_source.sample(clock_source.ctx,&sample))return false;
 struct syle_l1_latency_cpuid_regs out;
 if(!syle_l1_latency_cpuid(&l1_latency[id],id,leaf,sub,true,sample.tsc,&out))return false;
 *r=(struct fcp_result){.a=out.a,.b=out.b,.c=out.c,.d=out.d};
 return true;
}
#endif
#ifdef SYLE_HOST_PARALLEL
#undef log_text
#undef log_hex
#include "../../hvpp/hv/host/host_parallel.h"
extern "C" {
#include "../../include/syle/boot.h"
}
extern "C" {
#include "../../include/syle/host_ap.h"
}
extern "C" {
#include "../../include/syle/host_smp_boot.h"
}

#ifdef SYLE_WINDOWS_GUEST
/* All intervals use one owner's TSC. AP execution overlaps BSP execution
 * and mailbox wait, so their totals are intentionally reported separately. */
static struct {
 alignas(64) uint64_t runs,prepare,guest,restore;
} win_round[FW_CPU_CAPACITY];
#ifdef SYLE_TRACE_E1_CR8
/* Opt-in BSP-only diagnostic. Step native instructions so the hardware
 * performs MOV CR8 and updates the virtual APIC page exactly as usual. */
static struct {
 struct syle_e1_trace_state core;
 struct syle_e1_call_entry last_calls[16];
 struct syle_e1_write_entry writes[128];
} e1_trace;

static void e1_report(const char *boundary,uint64_t ip,uint64_t sp){
 const struct syle_e1_report_view view={
  boundary,e1_trace.core.sequence,e1_trace.core.entry_tpr,e1_trace.core.steps,e1_trace.core.lost,
  e1_trace.core.calls,e1_trace.core.count,e1_trace.core.interrupted_ip,e1_trace.core.handler_ip,
  e1_trace.core.iret_ip,e1_trace.core.interrupted_sp,ip,sp,*firmware_vm.bsp.tpr.value,
  e1_trace.last_calls,e1_trace.writes,
 };
 syle_report_e1_trace(&view);
}
static void e1_report_cb(void *c,const char *boundary,uint64_t ip,uint64_t sp){
 (void)c;e1_report(boundary,ip,sp);
}
static void e1_call_cb(void *c,unsigned slot,uint64_t ip,uint64_t target){
 (void)c;e1_trace.last_calls[slot].ip=ip;e1_trace.last_calls[slot].target=target;
}
static void e1_write_cb(void *c,unsigned idx,uint64_t ip,uint64_t val,unsigned before,unsigned after){
 (void)c;e1_trace.writes[idx].ip=ip;e1_trace.writes[idx].value=val;
 e1_trace.writes[idx].before=before;e1_trace.writes[idx].after=after;
}
struct e1_run_ctx { struct lvs_state *s; const struct lvs_ops *o; };
static bool e1_wr(uint32_t f,uint64_t v){
 auto *hc=static_cast<syle::hvcpu *>(syle_vmm_cpu_hvcpu(firmware_vm.vmm_owner,0));
 if(hc&&hc->has_typed_backend()&&(hc->quarantined()||hc->bound_pcpu()<0))
  return false;
 return wr(f,v);
}
static enum lvs_result e1_run_once_cb(void *c){
 struct e1_run_ctx *rc=(struct e1_run_ctx*)c;
 return firmware_run_cpu(0,fmp_owner(0),rc->s,rc->o,0,0);
}
static enum lvs_result e1_run(struct lvs_state *s,const struct lvs_ops *o){
 auto *hc=static_cast<syle::hvcpu *>(syle_vmm_cpu_hvcpu(firmware_vm.vmm_owner,0));
 if(hc&&hc->has_typed_backend()&&(hc->quarantined()||hc->bound_pcpu()<0))
  return LVS_BAD_STATE;
 struct e1_run_ctx rc={s,o};
 struct syle_e1_run_ops ops{};
 ops.ctx=&rc;
 ops.host_primary_caps=host_pool.bsp.host.caps.primary;
 ops.tpr_value=firmware_vm.bsp.tpr.value;
 ops.gpr=firmware_vm.bsp.native.gpr;
 ops.entry_status=&firmware_vm.bsp.native.entry_status;
 ops.resume=&firmware_vm.bsp.native.resume;
 ops.rd=rd;
 ops.wr=e1_wr;
 ops.fetch=io_instruction_fetch;
 ops.read_reg=vcpu_reg_read;
 ops.run_once=e1_run_once_cb;
 ops.record_call=e1_call_cb;
 ops.record_write=e1_write_cb;
 ops.report=e1_report_cb;
 return syle_bsp_e1_run(&e1_trace.core,&ops);
}
#endif
static enum lvs_result win_run(unsigned id,struct lvs_state *s,const struct lvs_ops *o){
 auto *cpu=static_cast<struct lvn_context *>(o?o->ctx:0);
 const uint64_t start=fmp_tsc();
#ifdef SYLE_TRACE_E1_CR8
 const enum lvs_result result=!id?e1_run(s,o):firmware_run_cpu(id,fmp_owner(id),s,o,0,0);
#else
 const enum lvs_result result=firmware_run_cpu(id,fmp_owner(id),s,o,0,0);
#endif
 const uint64_t end=fmp_tsc();
 if(result==LVS_EXIT&&cpu&&cpu->entry_status==1&&start<=cpu->entry_tsc&&
    cpu->entry_tsc<=cpu->exit_tsc&&cpu->exit_tsc<=end){
  win_round[id].runs++;
  win_round[id].prepare+=cpu->entry_tsc-start;
  win_round[id].guest+=cpu->exit_tsc-cpu->entry_tsc;
  win_round[id].restore+=end-cpu->exit_tsc;
 }
 return result;
}
#define FMP_RUN_STATE(id,s,o) win_run(id,s,o)
#else
#define FMP_RUN_STATE(id,s,o) firmware_run_cpu(id,fmp_owner(id),s,o,0,0)
#endif
#if defined(SYLE_RUNTIME_PARALLEL) && defined(SYLE_NESTED_VMX)
/* A physical owner can finish register-only KVM accesses without a
 * round trip to the device coordinator. The VMCS12 and register bank
 * belong exclusively to this vCPU until the group is joined. */
struct fmp_burst_ctx { struct fmp_cpu *ap; struct firmware_ap_cpu *vcpu; };
static bool fmp_burst_idle(void *c){return firmware_vcpu_events_idle(&((struct fmp_burst_ctx*)c)->vcpu->execution);}
static bool fmp_burst_read(void *c,uint32_t f,uint64_t *v){return lvb_read(&((struct fmp_burst_ctx*)c)->ap->session.backend,f,v);}
static bool fmp_burst_write(void *c,uint32_t f,uint64_t v){struct fmp_cpu *a=((struct fmp_burst_ctx*)c)->ap;return a->session.ops.vmwrite(&a->session.backend,f,v);}
static bool fmp_burst_can_enter(void *c){(void)c;return fw_memory_can_enter();}
static bool fmp_burst_enter(void *c){return lvn_enter(&((struct fmp_burst_ctx*)c)->vcpu->execution.native);}
static bool fmp_nested_register_burst(struct fmp_cpu *ap,struct firmware_ap_cpu *vcpu,unsigned id){
 struct fmp_burst_ctx bctx={ap,vcpu};
 struct vmx_nested_register_burst_ops ops{};
 ops.ctx=&bctx;
 ops.gpr=vcpu->execution.native.gpr;
 ops.entry_status=&vcpu->execution.native.entry_status;
 ops.resume=&vcpu->execution.native.resume;
 ops.vcpu_entries=&vcpu->entries;
 ops.ap_entries=&ap->entries;
 ops.events_idle=fmp_burst_idle;
 ops.read_field=fmp_burst_read;
 ops.write_field=fmp_burst_write;
 ops.read_reg=vcpu_reg_read;
 ops.write_reg=vcpu_reg_write;
 ops.can_enter=fmp_burst_can_enter;
 ops.enter=fmp_burst_enter;
 return vmx_nested_glue_register_burst(&firmware_vm.nested[id],&ops);
}

/* Called with this guest's FX/MSR bank installed and host IRQs disabled.
 * Finish the state capture and host restore even after a later entry fails. */
static bool fmp_nested_enter(void *native_context){
 auto *vcpu=reinterpret_cast<struct firmware_ap_cpu *>(static_cast<char *>(native_context)-
                                      offsetof(struct firmware_ap_cpu,execution.native));
 unsigned id=(unsigned)(vcpu-firmware_vm.aps)+1;
 struct fmp_cpu *ap=&host_pool.aps[fmp_owner(id)-1];
 if(!fw_memory_can_enter()||!lvn_enter(native_context))return false;
 ap->register_burst_ok=fmp_nested_register_burst(ap,vcpu,id);
 return true;
}
#endif
static enum lvs_result fmp_run_guest(unsigned id,struct lvs_state *state,const struct lvs_ops *ops){
 return FMP_RUN_STATE(id,state,ops);
}
static bool fmp_guest_view(unsigned id,uint64_t current,bool fast,struct syle_hmp_guest_view *view){
 *view={};view->memory=firmware_vm.memory;view->reset_rip=(uintptr_t)fallback;
 (void)current;(void)fast;
 if(!id)return true;
 if(id>=FW_CPU_COUNT)return false;
 struct firmware_ap_cpu *vcpu=&firmware_vm.aps[id-1];
 view->l1_page=vcpu->page;view->native=&vcpu->execution.native;
 view->state=&vcpu->execution.state;view->ops=&vcpu->execution.state_ops;
#ifdef SYLE_NESTED_VMX
 if(firmware_vm.nested_enabled)view->l2_page=firmware_vm.nested[id].cpu.page;
#if defined(SYLE_RUNTIME_PARALLEL)
 if(fast&&firmware_vm.nested_enabled&&current==vcpu->page&&firmware_vcpu_events_idle(&vcpu->execution)&&
    vcpu->execution.mode.ia32e&&(vcpu->execution.mode.cr4&0x2000)&&firmware_vm.nested[id].vmcs.active)
  view->fast_enter=fmp_nested_enter;
#endif
#endif
#ifdef FMP_EXIT_SNAPSHOT
 static_assert(FMP_EXIT_FIELD_COUNT==SYLE_HMP_EXIT_FIELDS,"AP VMCS exit snapshot layout");
 view->cached_fields=vcpu->exit_fields;view->cached_count=&vcpu->exit_cached;
#endif
 return true;
}
extern "C" bool firmware_managed_host_start(const struct syle_boot_info *boot){
 struct syle_host_mp_ops ops{};
 ops.memory=&memory_ops;
 ops.describe=fmp_guest_view;
 ops.run_guest=fmp_run_guest;
 ops.program_reset=fwh_program_reset;
 ops.rebind_vmcs=fwh_rebind_vmcs;
 ops.fatal=fatal;
#ifdef SYLE_BOOT_PERF
 ops.boot_mark=perf_early_mark;
#endif

 if(!syle_host_mp_start(boot,&ops))return false;
#ifdef SYLE_WINDOWS_GUEST
 win_restart_host=boot->restart_host==1;
#endif
 return true;
}
#ifndef SYLE_RUNTIME_PARALLEL
typedef __uint128_t fmp_cpu_mask;
static enum lvs_result fmp_run_group_local(unsigned id){
 return FMP_RUN_STATE(id,&firmware_vm.bsp.state,&firmware_vm.bsp.state_ops);
}
#endif /* fixed one-to-one host profile */

#ifdef SYLE_NESTED_VMX
#ifndef SYLE_RUNTIME_PARALLEL
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_NESTED_VMX)
static bool nested_win_has_event(unsigned id);
#endif
#include "../../hvpp/hv/vmx/nested/vmx_nested_parallel.h"
static enum lvs_result fmp_fixed_solo_cb(void *c,unsigned owner){
 (void)c;return owner?FW_AP_RUN():FMP_RUN_STATE(0,&firmware_vm.bsp.state,&firmware_vm.bsp.state_ops);
}
static bool fmp_fixed_eligible_cb(void *c,unsigned id){
 (void)c;struct nested_l1_context *peer=&firmware_vm.nested[id];
 if(!peer->entry.suspended||peer->entry.halted||peer->entry.prefetched)return false;
#ifdef SYLE_WINDOWS_GUEST
 if(nested_win_has_event(id))return false;
#endif
#ifdef SYLE_L2_TSC_SCALING
 if(peer->entry.tsc_sequence&&!m2_hv_ref_sequence_valid(peer->entry.tsc_sequence))return false;
#endif
 return true;
}
static bool fmp_fixed_prepare_cb(void *c,unsigned id,uint32_t *saved_resume){
 const struct vmx_nested_glue *glue=(const struct vmx_nested_glue*)c;
 struct nested_l1_context *peer=&firmware_vm.nested[id];
 uint64_t ticks;
 if(!vmx_nested_glue_preempt_ticks(glue,peer,&ticks)||
    !syle_hmp_owner_switch(id,*peer->l1_page,peer->cpu.page)||
    !syle_hmp_owner_write(id,0x482e,ticks))return false;
 *saved_resume=peer->l1_native->resume;
 peer->l1_native->resume=peer->cpu.launched;
 return true;
}
static bool fmp_fixed_group_cb(void *c,const bool *run,unsigned count,enum lvs_result *outcomes,bool *valid_exits){
 (void)c;struct syle_hmp_job jobs[SYLE_HMP_MAX_LANES]={};
 for(unsigned id=0;id<count;id++)
  if(run[id]){jobs[id].active=true;jobs[id].vcpu=id;jobs[id].tag=1;}
 if(!syle_hmp_native_group(jobs,count,fmp_run_group_local,safe))return false;
 for(unsigned id=0;id<count;id++){
  outcomes[id]=jobs[id].result;
  valid_exits[id]=jobs[id].valid_exit;
 }
 return true;
}
static void fmp_fixed_overlap_cb(void *c,uint64_t entered){
 (void)c;syle_rp_fixed_overlap(&firmware_vm.bsp.native,firmware_vm.aps,FW_CPU_COUNT,(__uint128_t)entered,true);
}
static bool fmp_fixed_restore_cb(void *c,unsigned id,uint32_t saved_resume,enum lvs_result outcome){
 (void)c;struct nested_l1_context *peer=&firmware_vm.nested[id];
 peer->l1_native->resume=saved_resume;
 peer->entry.outcome=outcome;
 peer->entry.prefetched=true;
 return syle_hmp_owner_switch(id,peer->cpu.page,*peer->l1_page);
}
/* Prepare suspended peers without changing the coordinator's current owner.
 * Each submitted VM-entry finishes before any of these exits is emulated.
 * A prefetched exit is consumed once, in that vCPU's normal dispatch slot. */
static enum lvs_result fmp_nested_run(struct nested_l1_context *local,bool pair){
 struct vmx_nested_glue glue=nested_glue();
 struct vmx_nested_fixed_group_io io{};
 io.ctx=&glue;
 io.owner=(unsigned)(local-firmware_vm.nested);
 io.vcpu_count=FW_CPU_COUNT;
 io.host_cpu_count=host_pool.count;
 io.pair=pair;
 io.run_solo=fmp_fixed_solo_cb;
 io.peer_eligible=fmp_fixed_eligible_cb;
 io.prepare_peer=fmp_fixed_prepare_cb;
 io.run_group=fmp_fixed_group_cb;
 io.record_overlap=fmp_fixed_overlap_cb;
 io.restore_peer=fmp_fixed_restore_cb;
 io.fatal=fatal;
 return vmx_nested_run_fixed_group(&io);
}
#else
#include "../../hvpp/hv/vmx/nested/vmx_nested_parallel.h"
static bool fmp_np_eligible(void *c,unsigned id){
 (void)c;
 struct nested_l1_context *peer=&firmware_vm.nested[id];
 if(!peer->entry.suspended||peer->entry.halted||peer->entry.prefetched||(id&&peer->pause_backoff))return false;
#ifdef SYLE_L2_TSC_SCALING
 if(peer->entry.tsc_sequence&&!m2_hv_ref_sequence_valid(peer->entry.tsc_sequence))return false;
#endif
 return true;
}
static bool fmp_np_prepare(void *c,unsigned owner,unsigned id,uint64_t *prev_page,unsigned *prev_resume){
 (void)c;
 struct nested_l1_context *peer=&firmware_vm.nested[id];
 const struct vmx_nested_glue glue=nested_glue();
 uint64_t ticks=0;
 if(!vmx_nested_glue_preempt_ticks(&glue,peer,&ticks))fatal();
 uint64_t current=owner?host_pool.aps[owner-1].session.backend.current:host_pool.bsp.backend.current;
 if(!syle_hmp_owner_switch(owner,current,peer->cpu.page)||!syle_hmp_owner_write(owner,0x482e,ticks))fatal();
 *prev_page=current;*prev_resume=peer->l1_native->resume;
 peer->l1_native->resume=peer->cpu.launched;
 return true;
}
static enum lvs_result fmp_np_run_bsp(void *c,unsigned id,bool *valid_exit){
 (void)c;
 struct nested_l1_context *p=&firmware_vm.nested[id];
 enum lvs_result r=firmware_run_cpu(id,0,p->l1_state,p->l1_ops,0,0);
 *valid_exit=false;
 if(r==LVS_EXIT&&p->l1_native->entry_status==1){
  uint64_t reason=0;
  if(!lvb_read(&host_pool.bsp.backend,0x4402,&reason))fatal();
  *valid_exit=!(reason>>16);
 }
 return r;
}
static void fmp_np_account(void *c,unsigned owner,unsigned id,bool valid_exit,
                           uint64_t *entry_tsc,uint64_t *exit_tsc,uint64_t *skew){
 (void)c;(void)valid_exit;
 struct nested_l1_context *p=&firmware_vm.nested[id];
 *entry_tsc=p->l1_native->entry_tsc;*exit_tsc=p->l1_native->exit_tsc;
 *skew=owner?host_pool.aps[owner-1].tsc_uncertainty:0;
}
static void fmp_np_pair_overlap(void *c,unsigned oa,unsigned va,unsigned ob,unsigned vb,uint64_t total_skew){
 (void)c;
 uint64_t overlap=fmp_overlap(firmware_vm.nested[va].l1_native,firmware_vm.nested[vb].l1_native,total_skew);
 if(!overlap)return;
 host_pool.aps[ob-1].nested_pairs++;host_pool.aps[ob-1].overlap_ticks+=overlap;
 if(oa){host_pool.aps[oa-1].nested_pairs++;host_pool.aps[oa-1].overlap_ticks+=overlap;}
}
static void fmp_np_all_overlap(void *c){(void)c;host_pool.all_nested_overlaps++;}
static void fmp_np_restore(void *c,unsigned owner,unsigned id,uint64_t prev_page,unsigned prev_resume,
                           enum lvs_result outcome){
 (void)c;
 struct nested_l1_context *peer=&firmware_vm.nested[id];
 peer->l1_native->resume=prev_resume;peer->entry.outcome=outcome;peer->entry.prefetched=true;
 if(!syle_hmp_owner_switch(owner,peer->cpu.page,prev_page))fatal();
}
static enum lvs_result fmp_nested_run(struct nested_l1_context *local,bool pair){
 unsigned local_id=(unsigned)(local-firmware_vm.nested);
 struct vmx_nested_parallel_io io{};
 io.ctx=&firmware_vm;
 io.vcpu_count=FW_CPU_COUNT;
 io.host_cpu_count=FMP_HOST_CPUS;
 io.local_vcpu_id=local_id;
 io.pair=pair;
 io.peer_eligible=fmp_np_eligible;
 io.prepare_peer=fmp_np_prepare;
 io.run_bsp=fmp_np_run_bsp;
 io.fatal=fatal;
 io.account_overlap=fmp_np_account;
 io.record_pair_overlap=fmp_np_pair_overlap;
 io.record_all_overlap=fmp_np_all_overlap;
 io.restore_peer=fmp_np_restore;
 return vmx_nested_run_parallel_group(&io);
}
#endif
#endif
#define log_text observation_text
#define log_hex observation_hex
#endif
#include "../../hvpp/vm/devices/pio_adapters.h"
extern "C" {
#include "../arch/x86/vmx/io_instruction.h"
}
#include "../../hvpp/vm/ap_runtime.h"
static bool firmware_apic_mov(const struct fmm_memory *m,const struct fat_exit *e,
                              const uint64_t *g,struct guest_mmio_mov *mov){
 return firmware_device_mov(m,e,g,mov,0xfee00000,4);
}
static size_t ap_rt_io_fetch(void *ctx,uint64_t rip,uint8_t bytes[15]){
 (void)ctx;return io_instruction_fetch(rip,bytes);
}
static bool ap_rt_vmwrite(void *ctx,uint32_t field,uint64_t value){
 (void)ctx;return wr(field,value);
}
static struct guest_apic *firmware_lapic(unsigned id){
 return id?&firmware_vm.aps[id-1].execution.lapic:&firmware_vm.bsp.lapic;
}
#if defined(SYLE_TRACE_L2_CLOCK) || defined(SYLE_TRACE_L1_LATENCY)
static void ap_lapic_trace(unsigned id,const struct guest_apic *apic,uint64_t now,uint64_t deadline){
#ifdef SYLE_TRACE_L1_LATENCY
 struct l1_latency *trace=&l1_latency[id];
 if(trace->active&&apic->timer.last_expirations&&(apic->irq.svr&0x100)&&
    !(apic->timer.lvt&0x10000)){
  uint64_t late=(now-deadline)/(10*LAPIC_TIMER_BASE_TICKS);
  if(late>trace->poll_delay_max)trace->poll_delay_max=late;
  if(!trace->irq_pending)trace->irq_pending=firmware_vm.bsp.firmware_apic.reference;
  if(apic->timer.lvt&0x20000)trace->timer_periodic+=apic->timer.last_expirations;
  else trace->timer_oneshot++;
 }
#endif
#ifdef SYLE_TRACE_L2_CLOCK
 unsigned vector=apic->timer.lvt&255;
 if(vector==0xec&&!(apic->timer.lvt&(1u<<16))&&apic->timer.last_expirations){
  struct syle_vm_nested_timer_counters *t=&nested_timer_counters[id];
  uint64_t late=(now-deadline)/(10*LAPIC_TIMER_BASE_TICKS);
  t->l1_expired+=apic->timer.last_expirations;
  t->l1_batched+=apic->timer.last_expirations-1;
  t->l1_late_ticks+=late;
  if(late>t->l1_max_late)t->l1_max_late=late;
 }
#endif
}
#endif
static bool linux_lapic_poll(unsigned id,uint64_t *now){
 return syle_ap_lapic_poll(firmware_lapic(id),firmware_vm.bsp.firmware_apic.reference,
  firmware_vm.bsp.firmware_apic.clock.timer.origin,&firmware_vm.smp.timer_backlog[id],id,now,
#if defined(SYLE_TRACE_L2_CLOCK) || defined(SYLE_TRACE_L1_LATENCY)
  ap_lapic_trace
#else
  NULL
#endif
 );
}
#ifdef SYLE_NESTED_VMX
static bool nested_l1_irq_poll(uint8_t *vector){
 unsigned id=firmware_vm.nested_current-firmware_vm.nested;
 uint64_t now;
 return linux_lapic_poll(id,&now)&&guest_apic_select(firmware_lapic(id),vector);
}
static bool nested_l1_irq_accept(uint8_t vector){
 struct guest_apic *apic=firmware_lapic(firmware_vm.nested_current-firmware_vm.nested);
 if(!guest_apic_accept(apic,vector))return false;
#ifdef SYLE_TRACE_L2_CLOCK
 if(vector==0xec)nested_timer_counters[firmware_vm.nested_current-firmware_vm.nested].l1_reflect++;
#endif
 return true;
}
#endif
#ifdef SYLE_TRACE_WINDOWS_IPI
/* Written only by the coordinator. The IRR slot belongs to the first source
 * that made it pending, even if later IPIs coalesce into the same vector. */
static uint8_t win_pending_ipi[FW_CPU_CAPACITY][256];
static struct {
 uint64_t accepted[FW_CPU_CAPACITY][FW_CPU_CAPACITY];
 uint64_t groups[FW_CPU_CAPACITY],overlapping;
} win_ipi_profile;
static bool win_post_receipt_group;
#endif
#ifdef SYLE_TRACE_L1_LATENCY
static void ap_irq_blocked(unsigned id,bool selected,uint64_t flags,uint64_t block){
  struct l1_latency *t=&l1_latency[id];
  if(id&&t->active&&t->irq_pending){
   uint64_t age=firmware_vm.bsp.firmware_apic.reference-t->irq_pending;
   if(age>t->blocked_age){
    const struct firmware_ap_cpu *ap=&firmware_vm.aps[id-1];
    t->blocked_age=age;t->blocked_rip=ap->last_rip;t->blocked_exit=ap->last_reason;
    t->blocked_operand=ap->last_reason==48?ap->last_operand:0;
    t->blocked_gate=!selected?1:!(flags&512)?2:(block&3)?3:4;
   }
  }
}
#endif
static bool linux_lapic_before(unsigned id,unsigned *injected){
 struct guest_apic *apic=firmware_lapic(id);
 uint64_t now;
 if(!linux_lapic_poll(id,&now))return false;
#ifdef SYLE_WINDOWS_GUEST
 win_pmu_interrupt(id?&firmware_vm.aps[id-1].execution.native:&firmware_vm.bsp.native,apic);
 if(apic->nmi_pending){
  if(!win_nmi_before(id?&firmware_vm.aps[id-1].execution:&firmware_vm.bsp,injected))return false;
  if(*injected)return true;
 }
#endif
 struct firmware_vcpu_execution *execution=id?&firmware_vm.aps[id-1].execution:&firmware_vm.bsp;
 return syle_ap_lapic_stage(apic,&execution->event_commit,id,injected,rd,pic_write,
#ifdef SYLE_TRACE_L1_LATENCY
  ap_irq_blocked
#else
  NULL
#endif
 );
}
static bool record_lapic_accept(unsigned id,unsigned vector){
 (void)id;(void)vector;
#ifdef SYLE_TRACE_WINDOWS_IPI
 uint8_t source=win_pending_ipi[id][vector];
 if(source){
  win_ipi_profile.accepted[source-1][id]++;
  win_pending_ipi[id][vector]=0;
 }
#endif
#ifdef SYLE_TRACE_L1_LATENCY
 struct l1_latency *trace=&l1_latency[id];
 if(trace->active&&trace->irq_pending&&vector==(firmware_lapic(id)->timer.lvt&255)){
  /* The reference used to stage this entry excludes guest execution after injection. */
  uint64_t delay=firmware_vm.bsp.firmware_apic.reference-trace->irq_pending;
  if(delay>trace->inject_delay_max)trace->inject_delay_max=delay;
  struct lhc_sample sample;
  if(!clock_source.sample(clock_source.ctx,&sample))return false;
  trace->last_irq=sample.tsc;
  trace->irq_pending=0;
  trace->irqs++;
 }
#endif
#ifdef SYLE_TRACE_L2_CLOCK
 if(vector==0xec)nested_timer_counters[id].l1_accept++;
#endif
 return true;
}
#ifdef SYLE_WINDOWS_GUEST
static bool ap_lapic_eoi(unsigned vector){return ioapic_eoi(&firmware_vm.devices->state->ioapic.io,vector);}
#endif
static bool linux_lapic_register(unsigned id,uint32_t off,bool write,uint32_t *value){
 uint64_t now;if(!linux_lapic_poll(id,&now))return false;
 return syle_ap_lapic_access(firmware_lapic(id),id,off,write,value,now,
  &firmware_vm.smp.svr_changes,&firmware_vm.smp.timer_backlog[id],
#ifdef SYLE_WINDOWS_GUEST
  id?firmware_vm.aps[id-1].execution.tpr.value:NULL,ap_lapic_eoi
#else
  NULL,NULL
#endif
 );
}
static bool bsp_mmio_fiap_read_cb(void *c,const struct fmm_memory *m,const struct fat_exit *e){
 (void)c;return fiap_mmio(&firmware_vm.bsp.firmware_apic.device,&firmware_vm.bsp.irq_session,firmware_vm.bsp.native.gpr,m,e,0,pic_write)==FAT_COMMITTED;
}
static bool bsp_mmio_prepare_handoff_cb(void *c){
 (void)c;
 return firmware_lapic_prepare_handoff(&firmware_vm.bsp.lapic,&firmware_vm.bsp.firmware_apic.device.apic,
  &firmware_vm.bsp.irq_session,firmware_vm.bsp.firmware_apic.clock.timer.origin,
  firmware_vm.bsp.legacy_pic.runtime.inflight||firmware_vm.bsp.legacy_pic.window||firmware_vm.bsp.irq_window.armed);
}
static bool bsp_mmio_lapic_reg_cb(void *c,unsigned id,uint32_t off,bool write,uint32_t *value){
 (void)c;return linux_lapic_register(id,off,write,value);
}
static bool bsp_mmio_reg_write_cb(void *c,unsigned reg,uint64_t value){
 (void)c;return reg_write(reg,value);
}
static bool linux_bsp_mmio(const struct fmm_memory *m,const struct fat_exit *e){
 struct syle_ap_bsp_lapic_mmio_ops ops{};
 ops.gpr=firmware_vm.bsp.native.gpr;
 ops.handoff=&firmware_vm.smp.handoff;
 ops.decode_mov=firmware_apic_mov;
 ops.fiap_mmio_read=bsp_mmio_fiap_read_cb;
 ops.prepare_handoff=bsp_mmio_prepare_handoff_cb;
 ops.lapic_reg=bsp_mmio_lapic_reg_cb;
 ops.reg_write=bsp_mmio_reg_write_cb;
 ops.wr=wr;
 return syle_ap_bsp_lapic_mmio(m,e,&ops);
}
static bool ap_start_switch(void *ctx,uint64_t from,uint64_t to){
 (void)ctx;return FW_SWITCH(from,to);
}
static void ap_start_restore_failed(void *ctx){(void)ctx;fatal();}
static bool ap_program_reset(void *ctx){
 (void)ctx;
#ifdef SYLE_HOST_PARALLEL
 firmware_vm.aps[firmware_vm.selected_ap-1].exit_cached=0;
 return syle_hv_reset_lane(firmware_vm.selected_ap,(uintptr_t)(fallback_stack+sizeof fallback_stack),(uintptr_t)fallback);
#else
 return fwh_program_reset(&host_pool.bsp.host,(uintptr_t)(fallback_stack+sizeof fallback_stack),(uintptr_t)fallback);
#endif
}
#ifdef SYLE_WINDOWS_GUEST
static bool ap_reset_irq(void *ctx){
 (void)ctx;
 bool ok=win_tpr_bind(&firmware_ap.execution.tpr,0);
#ifdef SYLE_HOST_PARALLEL
 if(ok)ok=(!syle_mach_active_profile()->msr_bmp||win_enable_msr_bitmap());
 if(ok&&firmware_vm.interrupts.native_pause)ok=win_allow_native_pause();
#endif
 return ok;
}
#endif
static bool ap_start_reset(void *ctx,unsigned id){
 auto *vm=static_cast<struct firmware_vm *>(ctx);
 struct firmware_ap_cpu *ap=&vm->aps[id-1];
 struct syle_ap_reset reset{};
 reset.ctx=ctx;
 reset.ap=ap;
 reset.reset_gpr=host_pool.bsp.host.plan.gpr;
 reset.backlog=&vm->smp.timer_backlog[id];
 reset.runtime_smp=syle_mach_active_profile()->runtime_smp;
 reset.vmx_tsc_policy=syle_mach_active_profile()->win_guest_policy;
#ifdef SYLE_TRACE_WINDOWS_IPI
 reset.pending_ipi=win_pending_ipi[id];
#endif
 reset.bsp_page=host_pool.bsp.host.vmcs.page;
 reset.epoch=vm->bsp.firmware_apic.epoch;
 reset.reference=vm->bsp.firmware_apic.reference;
 reset.max_gap=clock_source.max_gap;
 reset.handoff=vm->smp.handoff;
#ifdef SYLE_WINDOWS_GUEST
 reset.exception_bitmap=win_irq_active()?0x40:0x42;
 reset.bind_irq=win_irq_active()?ap_reset_irq:0;
#else
 reset.exception_bitmap=0x42;
#endif
 reset.switch_page=ap_start_switch;
 reset.read=rd_ctx;
 reset.write=pic_write;
 reset.program_reset=ap_program_reset;
 reset.mode_commit=commit_vcpu_mode;
 reset.restore_failed=ap_start_restore_failed;
 return syle_ap_reset_cpu(&reset);
}
static void ap_ipi_delivered(unsigned sender,unsigned id,unsigned vector,bool nmi,bool fresh){
 (void)fresh;(void)sender;(void)vector;
 if(!id)perf_queue(nmi?"ipi_nmi":"ipi",vector,sender);
 if(nmi)return;
#ifdef SYLE_TRACE_WINDOWS_IPI
 if(fresh&&id&&sender&&id!=sender)win_pending_ipi[id][vector]=sender+1;
#endif
#ifdef SYLE_HOST_PARALLEL
#ifdef SYLE_RUNTIME_PARALLEL
 if(fmp_owner(id)!=fmp_owner(sender))host_pool.cross_ipis++;
#else
 if(id!=sender)host_pool.cross_ipis++;
#endif
#endif
}
static bool firmware_lapic_ipi(unsigned sender,uint32_t high,uint32_t command){
 return syle_ap_route_vm_ipi(firmware_vm.vm_handle,FW_CPU_COUNT,sender,high,command,
                             syle_mach_active_profile()->win_guest_policy,firmware_lapic,ap_ipi_delivered);
}
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_NESTED_VMX)
static bool nested_bsp_lapic_cb(void *c,unsigned off,bool w,uint32_t *v){(void)c;return win_bsp_lapic_register(off,w,v);}
static bool nested_ap_lapic_cb(void *c,unsigned id,unsigned off,bool w,uint32_t *v){(void)c;return linux_lapic_register(id,off,w,v);}
static bool nested_ipi_cb(void *c,unsigned id,uint32_t h,uint32_t l){(void)c;return firmware_lapic_ipi(id,h,l);}
static void nested_priority_cb(void *c,const char *tag,uint8_t old_tpr,uint8_t new_tpr){(void)c;perf_priority(tag,old_tpr,new_tpr,0);}
static bool nested_lapic_register(unsigned id,unsigned off,bool write,uint32_t *value){
 return syle_girq_nested_lapic_register(firmware_vm.smp.handoff,id,FW_CPU_COUNT,off,write,value,
  id<FW_CPU_COUNT?firmware_lapic(id):NULL,&firmware_vm.smp.icr_low,&firmware_vm.smp.icr_high,
  0,nested_bsp_lapic_cb,nested_ap_lapic_cb,nested_ipi_cb);
}
static bool nested_win_cr8(unsigned id,bool write,uint64_t *value){
 volatile uint8_t *shadow=id>=FW_CPU_COUNT?NULL:(!id?firmware_vm.bsp.tpr.value:firmware_vm.aps[id-1].execution.tpr.value);
 return syle_girq_nested_cr8(win_irq_active(),id,FW_CPU_COUNT,write,value,
  id<FW_CPU_COUNT?firmware_lapic(id):NULL,shadow,0,nested_priority_cb);
}
static bool nested_win_has_event(unsigned id){
 return syle_girq_nested_has_event(win_irq_active(),id,FW_CPU_COUNT,id<FW_CPU_COUNT?firmware_lapic(id):NULL);
}
static int nested_win_l2_interrupt(unsigned id,uint32_t pin,uint64_t block,
                                   uint64_t rflags,uint64_t *entry_event,
                                   bool *halted,bool *want_window){
 *want_window=false;
 if(!win_irq_active()||id>=FW_CPU_COUNT)return 0;
 const struct syle_l2_event_ops ops={win_pmu_interrupt,linux_lapic_poll};
 return syle_l2_interrupt(firmware_lapic(id),id?&firmware_vm.aps[id-1].execution.native:&firmware_vm.bsp.native,
                          id,&ops,pin,block,rflags,entry_event,halted,want_window);
}
static bool nested_win_l2_stage(unsigned id,uint64_t event){
 return syle_l2_stage(firmware_lapic(id),&firmware_vm.interrupts,id,event,pic_write);
}

#endif
static bool bsp_icr_send_ipi_cb(void *c,unsigned sender,uint32_t high,uint32_t low){
 (void)c;return firmware_lapic_ipi(sender,high,low);
}
static bool firmware_icr(const struct fmm_memory *m,const struct fat_exit *e){
 const struct syle_ap_start_ops start_ops={&firmware_vm,FW_CPU_COUNT,&firmware_vm.selected_ap,host_pool.bsp.host.vmcs.page,
  firmware_vm.aps,ap_start_switch,pic_write,ap_start_reset,ap_start_restore_failed};
 struct syle_ap_bsp_icr_mmio_ops ops{};
 ops.gpr=firmware_vm.bsp.native.gpr;
 ops.handoff=firmware_vm.smp.handoff;
 ops.icr_high=&firmware_vm.smp.icr_high;
 ops.icr_low=&firmware_vm.smp.icr_low;
 ops.start_ops=&start_ops;
 ops.decode_mov=firmware_apic_mov;
 ops.send_ipi=bsp_icr_send_ipi_cb;
 ops.wr=wr;
 return syle_ap_bsp_icr_mmio(m,e,&ops);
}

extern "C" bool firmware_ap_mmio(void){
 const struct syle_hpet_clock_io clock=firmware_hpet_clock(&firmware_vm);
 struct syle_dev_exit_ap_mmio_dynamic dyn{};

  dyn.shared.vm=firmware_vm.vm_handle;
  dyn.shared.clock=&clock;
#ifdef SYLE_WINDOWS_GUEST
  dyn.shared.ioapic_active=win_irq_active();
#endif

 dyn.timer=&firmware_ap.timer;
 dyn.lapic=&firmware_ap.execution.lapic;
 dyn.gpr=firmware_ap.execution.native.gpr;
 dyn.rip=firmware_ap.last_rip;
 dyn.qualification=firmware_ap.last_qual;
 dyn.epoch=firmware_vm.bsp.firmware_apic.epoch;
 dyn.reference=firmware_vm.bsp.firmware_apic.reference;
 dyn.origin=firmware_vm.bsp.firmware_apic.clock.timer.origin;
 dyn.operand=&firmware_ap.last_operand;
 dyn.value=&firmware_ap.mmio_value;
 dyn.backlog=&firmware_vm.smp.timer_backlog[firmware_vm.selected_ap];
#ifdef SYLE_WINDOWS_GUEST
 dyn.tpr_shadow=firmware_ap.execution.tpr.value;
#endif
 dyn.id=firmware_vm.selected_ap;
 dyn.handoff=firmware_vm.smp.handoff;
 return syle_dev_exit_ap_mmio(&firmware_dev_ctx,&dyn);
}
static bool ap_reference(struct lhc_sample *s){
 return safe()&&clock_source.sample(clock_source.ctx,s)&&s->cpu==clock_source.properties.cpu&&
        s->epoch==firmware_vm.bsp.firmware_apic.epoch&&s->tsc>=firmware_vm.bsp.firmware_apic.reference&&
        s->tsc-firmware_vm.bsp.firmware_apic.reference<=clock_source.max_gap;
}
static bool ap_cache_sample(void *unused){
 (void)unused;struct lhc_sample sample;return ap_reference(&sample);
}
/* Faulting MSR instructions resume at their original RIP. */
[[maybe_unused]] static bool firmware_ap_msr_gp(void){
 struct syle_ap_event_ops ops{};
 ops.read=rd_ctx;
 ops.write=pic_write;
 return syle_ap_msr_gp(&firmware_ap.execution,firmware_vm.smp.handoff,&ops);
}
/* Read exit-only fields while the failed AP VMCS is still selected.
 * Preparation and switch failures have no current exit to diagnose. */
static bool firmware_ap_failure(const char *step,bool current_exit){
 return syle_ap_failure_report(&firmware_ap,firmware_vm.selected_ap,step,current_exit,rd);
}
static struct syle_ap_cpu_exit ap_cpu_exit_view(void){
 return syle_ap_cpu_exit_view(&firmware_ap,syle_mach_active_profile()->win_guest_policy,firmware_vm.smp.handoff,
  rd,wr,de_mode_write,commit_vcpu_mode);
}
extern "C" bool firmware_ap_cr_exit(uint64_t len,uint64_t q){
 const struct syle_ap_cpu_exit cpu=ap_cpu_exit_view();
 return syle_ap_cr_exit(&cpu,len,q);
}
extern "C" bool firmware_ap_cache_exit(uint64_t len,uint64_t q){
 struct syle_ap_cache_ops ops{};
 ops.memory=firmware_vm.memory;
 ops.cache_allowed=fwb_cache_allowed();
 ops.fetch=io_instruction_fetch;
 ops.read_field=rd;
 ops.read_ctx=rd_ctx;
 ops.write_ctx=pic_write;
 ops.sample=ap_cache_sample;
 ops.maintain=cache_maintain;
 return syle_ap_cache_exit(&firmware_ap,len,q,&ops);
}
static bool ap_debug_gate_ok(void){struct fcmd_gate gate;return de_gate(&gate);}
extern "C" bool firmware_ap_debug_exit(uint64_t len,uint64_t q){
 struct syle_ap_debug_ops ops{};
 ops.fetch=io_instruction_fetch;
 ops.gate_ok=ap_debug_gate_ok;
 ops.read_field=rd;
 ops.write_ctx=irq_write;
 return syle_ap_debug_exit(&firmware_ap,len,q,&ops);
}
extern "C" bool firmware_ap_halt_exit(uint64_t len){
 const struct syle_ap_cpu_exit cpu=ap_cpu_exit_view();
 return syle_ap_halt_exit(&cpu,len);
}
extern "C" bool firmware_ap_pause_exit(uint64_t len){
#ifdef SYLE_TRACE_L1_LATENCY
 if(l1_latency[firmware_vm.selected_ap].active)l1_latency[firmware_vm.selected_ap].pauses++;
#endif
 const struct syle_mach_profile *build=syle_mach_active_profile();
 const struct syle_ap_pause_ops ops={firmware_vm.memory,firmware_vm.bsp.firmware_apic.reference,
     FW_CPU_COUNT,firmware_vm.smp.handoff,pause_read,pic_write,build->runtime_smp,build->win_guest_policy};
 return syle_ap_pause_exit(&firmware_ap,len,&ops);
}
static bool firmware_ap_instruction_gp(void *ctx){(void)ctx;return firmware_ap_msr_gp();}
static const struct cpu_instruction_io firmware_ap_instruction_io={0,rd_ctx,pic_write,firmware_ap_instruction_gp};
static bool ap_cpuid_base_cb(void *c,uint32_t leaf,uint32_t sub,struct fcp_result *r){
 (void)c;return fcats_query(&cpu,tsc_source_ready(),leaf,sub,r);
}
#ifdef SYLE_TRACE_L1_LATENCY
static bool ap_cpuid_l1_cb(void *c,unsigned id,uint32_t leaf,uint32_t sub,struct fcp_result *r){
 (void)c;return l1_latency_cpuid(id,leaf,sub,r);
}
#endif
#ifdef SYLE_WINDOWS_GUEST
static void ap_cpuid_id_cb(void *c,uint32_t leaf,struct fcp_result *r){
 (void)c;win_report_cpu_identity(&win_identity,leaf,r);
}
static void ap_cpuid_xstate_cb(void *c,uint32_t leaf,uint32_t sub,struct fcp_result *r){
 (void)c;win_xstate_cpuid(leaf,sub,firmware_ap.execution.native.extra_cr4,firmware_ap.execution.mode.cr4,r);
}
#endif
extern "C" bool firmware_ap_cpuid_query(void *ctx,uint32_t leaf,uint32_t sub,struct cpu_cpuid_result *out){
 (void)ctx;
 struct syle_ap_cpuid_ops ops{};
 ops.cpu_id=firmware_vm.selected_ap;
 ops.vcpu_count=FW_CPU_COUNT;
#if defined(SYLE_RUNTIME_SMP) || defined(SYLE_WINDOWS_GUEST)
 ops.advertise_topology=true;
#endif
#ifdef SYLE_NESTED_VMX
 ops.nested_enabled=firmware_vm.nested_enabled;
#endif
 ops.query_base=ap_cpuid_base_cb;
#ifdef SYLE_TRACE_L1_LATENCY
 ops.l1_latency_override=ap_cpuid_l1_cb;
#endif
#ifdef SYLE_WINDOWS_GUEST
 ops.extended_identity=true;
 ops.pmu_available=firmware_ap.execution.native.pmu_available;
 ops.pmu_cpuid_eax=GPM_CPUID_EAX;
 ops.pmu_cpuid_ebx=GPM_CPUID_EBX;
 ops.apply_identity=ap_cpuid_id_cb;
 ops.apply_xstate=ap_cpuid_xstate_cb;
#endif
 return syle_ap_cpuid_query(leaf,sub,out,&ops);
}
extern "C" bool firmware_ap_tsc_sample(void *ctx,uint64_t *value){
 (void)ctx;struct lhc_sample sample;if(!ap_reference(&sample))return false;*value=sample.tsc;return true;
}
#ifdef SYLE_WINDOWS_GUEST
static enum cpu_msr_model_result ap_msr_pmu_cb(void *c,uint32_t msr,bool write,uint64_t *operand){
 (void)c;
 enum gpm_result r=gpm_guest_msr(&firmware_ap.execution.native.pmu,firmware_ap.execution.native.pmu_available,msr,write,operand);
 return r==GPM_UNKNOWN?CPU_MSR_UNKNOWN:r==GPM_OK?CPU_MSR_VALID:CPU_MSR_GP;
}
static enum cpu_msr_model_result ap_msr_win_cb(void *c,uint32_t msr,bool write,uint64_t *operand){
 (void)c;
 enum win_msr_result r=win_model_msr(&firmware_ap.win_msrs,msr,write,operand);
 return r==WIN_MSR_INVALID?CPU_MSR_GP:r==WIN_MSR_VALID?CPU_MSR_VALID:CPU_MSR_UNKNOWN;
}
static bool ap_msr_pat_cb(uint64_t value){return win_types(value,true);}
static enum cpu_msr_model_result firmware_ap_msr_model(void *ctx,uint32_t msr,bool write,uint64_t *operand){
 (void)ctx;
 struct syle_ap_msr_model_ops ops{};
 ops.pmu_msr=ap_msr_pmu_cb;
 ops.model_msr=ap_msr_win_cb;
 ops.pat_types_valid=ap_msr_pat_cb;
 ops.rd=rd;
 ops.wr=wr;
 return syle_ap_msr_model_access(msr,write,operand,&ops);
}
#endif
static bool firmware_ap_extended_supported(void *ctx,uint32_t msr){(void)ctx;return disk_linux_msr_supported(msr);}
static bool firmware_ap_extended_msr(void *ctx,const struct cpu_instruction *i){
 (void)ctx;return disk_cpu_msr(i->gpr,&firmware_ap.execution.state,&firmware_ap.execution.microcode,i->rip,i->reason,i->length);
}
static bool firmware_ap_microcode(void *ctx,const struct cpu_instruction *i){
 (void)ctx;return lmc_msr(&firmware_ap.execution.microcode,i->gpr,i->rip,0,i->reason,i->length,0,pic_write);
}
static bool firmware_ap_platform_id(void *ctx,uint64_t *value){
 (void)ctx;struct fcp_result signature;
 return fcats_query(&cpu,tsc_source_ready(),1,0,&signature)&&fpid_read(signature.a,0x17,value);
}
static bool firmware_ap_write_efer(void *ctx,uint64_t value){
 (void)ctx;struct cpu_control_state next;
 return de_mode_write(&firmware_ap.execution.mode,FCM_EFER,value,&next)&&commit_vcpu_mode(&firmware_ap.execution.mode,&next);
}
extern "C" bool firmware_ap_msr_exit(const struct cpu_instruction *i){
 firmware_ap.last_operand=(uint32_t)i->gpr[2];
 struct cpu_msr_binding binding{};
 binding.extended=firmware_ap.execution.mode.ia32e&&firmware_vm.smp.handoff;
 binding.efer=firmware_ap.execution.mode.efer;
 binding.apic_base=UINT64_C(0xfee00800);
#ifdef SYLE_WINDOWS_GUEST
 binding.model=firmware_ap_msr_model;
#endif
 binding.extended_supported=firmware_ap_extended_supported;
 binding.extended_access=firmware_ap_extended_msr;
 binding.microcode=firmware_ap_microcode;
 binding.platform_id=firmware_ap_platform_id;
 binding.write_efer=firmware_ap_write_efer;
 return cpu_instruction_msr(i,&firmware_ap_instruction_io,&binding);
}
#ifdef SYLE_NESTED_VMX
static bool firmware_ap_nested_msr(void *ctx,const struct cpu_instruction *i){
 (void)ctx;return nested_read_msr(i->gpr,i->rip,i->length);
}
static bool firmware_ap_nested_instruction(void *ctx,const struct cpu_instruction *i,uint64_t flags){
 (void)ctx;
 const struct syle_nested_ops *ops=&firmware_vm.nested_ops;
 return ops->handle_insn&&ops->handle_insn(ops->ctx,firmware_vm.selected_ap,i->reason,i->rip,
  i->length,i->qualification,flags)==SYLE_NESTED_CONTINUE;
}
static bool firmware_ap_nested_exit(const struct cpu_instruction *i){
 const struct cpu_nested_binding binding={firmware_ap_nested_msr,firmware_ap_nested_instruction};
 return cpu_instruction_nested(i,&firmware_ap_instruction_io,&binding);
}
#endif
static size_t firmware_ap_pio_fetch(void *ctx,uint64_t rip,uint8_t *bytes){(void)ctx;return io_instruction_fetch(rip,bytes);}
static bool firmware_ap_pio_scalar(void *ctx,uint64_t q,uint64_t len,const uint8_t *bytes,size_t count){
 (void)ctx;return vmx_scalar_io_encoding(q,len,bytes,count);
}
static bool firmware_ap_disk_port(void *ctx,unsigned port){(void)ctx;return disk_port(&firmware_vm,port);}
#ifdef SYLE_FIRMWARE_PERSISTENT
static bool firmware_ap_passthrough_port(void *ctx,unsigned port){(void)ctx;return pci_pt_address(port,true);}
#endif
static bool firmware_ap_pio_pm(const struct vm_pio_request *r){
 uint64_t *g=r->instruction->gpr,ip=r->instruction->rip,q=r->instruction->qualification,len=r->instruction->length;
 bool ok=syle_bus_piix_exit(&firmware_vm.devices->state->pci,g,ip,0,q,len,firmware_vm.bsp.firmware_apic.epoch,firmware_vm.bsp.firmware_apic.reference,r->bytes,r->count,pic_write);
#ifdef SYLE_WINDOWS_GUEST
 if(ok&&q==0xb0040009)win_first_exit(&firmware_ap.pm1_read_seen,"WIN.AP_PM1_READ cpu=",firmware_vm.selected_ap);
#endif
 return ok;
}
static bool firmware_ap_pio_pm_cb(void *ctx,const void *request){
 (void)ctx;
 return firmware_ap_pio_pm(static_cast<const struct vm_pio_request *>(request));
}
static bool firmware_ap_pio_device(void *ctx,enum vm_pio_device device,const struct vm_pio_request *r){
 (void)ctx;
 uint64_t *g=r->instruction->gpr,ip=r->instruction->rip,q=r->instruction->qualification,len=r->instruction->length;
 switch(device){
#ifdef SYLE_WINDOWS_GUEST
 case VM_PIO_RESET:return persistent_cpu_reset(&firmware_vm,g,ip,q,len);
#endif
 case VM_PIO_CONFIG_PROBE:return persistent_cpu_config_probe(&firmware_vm,g,ip,q,len);
 case VM_PIO_DISK:return disk_cpu_io(&firmware_vm,g,ip,q,len,false);
 case VM_PIO_DISK_CONFIG:
  return syle_ap_disk_config(&firmware_vm,g,ip,q,len,disk_cpu_io,firmware_ap_pio_pm_cb,r);
 case VM_PIO_PCI_PM:return firmware_ap_pio_pm(r);
 default:return false;
 }
}
extern "C" bool firmware_ap_pio_exit(const struct cpu_instruction *i){
 const struct syle_bus_bsp_piix piix=firmware_piix(i->gpr);
 struct syle_dev_exit_dynamic dyn{};
 dyn.vm=firmware_vm.vm_handle;
 dyn.gpr=i->gpr;
 dyn.piix=&piix;
 dyn.pci_address=firmware_vm.devices->state->pci.pci.address;
 dyn.pic_active=firmware_vm.bsp.legacy_pic.active;
#ifdef SYLE_WINDOWS_GUEST
 dyn.ps2_observe=ps2_observe();
 dyn.rtc_calendar=firmware_vm.interrupts.active;
#endif
 return syle_dev_exit_ap_pio(&firmware_dev_ctx,i,&firmware_ap_instruction_io,&dyn);
}
extern "C" bool firmware_ap_route_debug_pf(void){
#ifdef SYLE_DEBUG_L1_PF
 return debug_pf_exit(firmware_vm.selected_ap,&firmware_ap.execution,firmware_ap.last_qual);
#else
 return false;
#endif
}
extern "C" bool firmware_ap_route_nested_msr(uint32_t index){
#ifdef SYLE_NESTED_VMX
 return vmx_nested_msr_supported(index);
#else
 (void)index;
 return false;
#endif
}
extern "C" bool firmware_ap_route_nested(const struct cpu_instruction *i){
#ifdef SYLE_NESTED_VMX
 return firmware_ap_nested_exit(i);
#else
 (void)i;
 return false;
#endif
}
static bool firmware_ap_instruction_route(const char **step){
 const struct syle_mach_profile *build=syle_mach_active_profile();
 return syle_route_ap_instruction(&firmware_ap,firmware_vm.smp.handoff,
#ifdef SYLE_NESTED_VMX
   firmware_vm.nested_enabled,
#else
   false,
#endif
#ifdef SYLE_DEBUG_L1_PF
   firmware_ap.execution.debug_pf.armed,
#else
   false,
#endif
   build->win_guest_policy,build->runtime_smp,&firmware_vm.tsc,step);
}

#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_RUNTIME_PARALLEL)
static bool linux_clock_read_exit(uint64_t reason){
 return syle_ap_clock_read_exit(reason,0,rd_ctx);
}
#endif
#if defined(SYLE_NESTED_VMX) && defined(SYLE_RUNTIME_PARALLEL)
static bool linux_nested_register_exit(uint64_t reason){
 return syle_ap_nested_register_exit(reason,0,rd_ctx);
}
#endif
/* Keep the advertised 10 MHz clock, using VMX scaling only while the
 * conversion from the outer hypervisor's reference page is valid. */
#ifdef SYLE_RUNTIME_SMP
static bool firmware_ap_tsc_update(void){
 bool uncertain_ok=true;
 bool parallel_invlpg=false;
#ifdef SYLE_RUNTIME_PARALLEL
 uncertain_ok=syle_hv_tsc_uncertain_ok(fmp_owner(firmware_vm.selected_ap),16384);
 parallel_invlpg=true;
#endif
 struct syle_ap_tsc_update_cfg cfg{};
 cfg.handoff=firmware_vm.smp.handoff;
 cfg.cpu_count=FW_CPU_COUNT;
 cfg.tsc_uncertain_ok=uncertain_ok;
 cfg.parallel_invlpg_opt=parallel_invlpg;
 cfg.primary_caps=host_pool.bsp.host.caps.primary;
 cfg.secondary_caps=host_pool.bsp.host.caps.secondary;
 cfg.vmx_multiplier=host_pool.reference_clock.vmx_multiplier;
 cfg.vmx_offset=host_pool.reference_clock.vmx_offset;
 cfg.tsc_origin=firmware_vm.tsc.origin;
 cfg.verified_sequence=host_pool.reference_clock.verified_sequence;
 cfg.verified_sequence_valid=m2_hv_ref_sequence_valid(host_pool.reference_clock.verified_sequence);
 cfg.read_field=rd;
 cfg.write_field=wr;
 return syle_ap_tsc_update(&firmware_ap,&cfg);
}
#endif
extern "C" bool firmware_ap_entry_debug_control(struct firmware_vcpu_execution *cpu){
#ifdef SYLE_DEBUG_L1_PF
 return debug_pf_control(cpu);
#else
 (void)cpu;
 return false;
#endif
}
#ifdef SYLE_DEBUG_L1_PF
#define AP_ENTRY_DEBUG true
#else
#define AP_ENTRY_DEBUG false
#endif
static bool ap_pe_event_cb(void *c,unsigned *vector){
 (void)c;return syle_ap_prepare_event_native(&firmware_ap.execution,firmware_vm.selected_ap,firmware_vm.smp.handoff,AP_ENTRY_DEBUG,vector);
}
#ifdef SYLE_WINDOWS_GUEST
static bool ap_pe_paging_cb(void *c){(void)c;return win_enable_paging(&firmware_ap.execution.native_paging);}
static bool ap_pe_tsc_cb(void *c,bool eligible){(void)c;return win_tsc_update(&firmware_ap.win_tsc,firmware_ap.tsc_adjustment,eligible);}
#endif
static bool ap_pe_fail_cb(void *c,const char *step,bool current_exit){(void)c;return firmware_ap_failure(step,current_exit);}
extern "C" bool firmware_ap_prepare_entry(unsigned *vector){
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
 const bool tsc_ok=syle_hv_tsc_uncertain_ok(fmp_owner(firmware_vm.selected_ap),16384);
#endif
 struct syle_ap_prepare_entry_ops ops{};
 ops.handoff=firmware_vm.smp.handoff;
 ops.cpu_count=FW_CPU_COUNT;
 ops.timer_shift=host_pool.bsp.host.caps.timer_shift;
#ifdef SYLE_WINDOWS_GUEST
 ops.extended_entry=true;
 ops.ia32e=firmware_ap.execution.mode.ia32e;
 ops.irq_active=win_irq_active();
#ifdef SYLE_HOST_PARALLEL
 ops.check_host_tsc_uncertainty=true;
 ops.host_tsc_uncertain_ok=tsc_ok;
#endif
 ops.native_pause=firmware_vm.interrupts.native_pause;
 ops.enable_paging=ap_pe_paging_cb;
 ops.update_tsc=ap_pe_tsc_cb;
#endif
#ifdef SYLE_RUNTIME_SMP
 ops.runtime_smp=true;
#endif
 ops.prepare_event=ap_pe_event_cb;
 ops.wr=wr;
 ops.report_failure=ap_pe_fail_cb;
 return syle_ap_prepare_entry_run(vector,&ops);
}
static bool firmware_ap_collect_exit(enum lvs_result run,unsigned vector){
 return syle_ap_collect_exit_native(&firmware_ap,firmware_vm.selected_ap,run,vector,
   AP_ENTRY_DEBUG,syle_mach_active_profile()->win_guest_policy);
}
#undef AP_ENTRY_DEBUG
static enum vm_exit_action firmware_ap_dispatch_cb(void *ctx,const struct vm_exit_info *info,bool (*handler)(const char **)){
 const unsigned selected=firmware_vm.selected_ap;
 const uint64_t reason=selected&&selected<FW_CPU_COUNT?firmware_ap.last_reason:UINT64_MAX;
 return syle_firmware_ap_registered(&firmware_vm,ctx,info,FW_CPU_COUNT,selected,reason,handler,firmware_ap_failure);
}
static bool firmware_ap_dispatch_entry(void){
 syle_firmware_ap_begin(&firmware_ap.entries,&firmware_ap.execution.native.resume);
#ifdef SYLE_NESTED_VMX
 if(firmware_vm.nested_enabled)firmware_vm.nested_current=&firmware_vm.nested[firmware_vm.selected_ap];
#endif
#ifdef SYLE_WINDOWS_GUEST
 uint64_t start=win_profile_start(firmware_ap.last_reason);
#endif
 struct vm_exit_info info=firmware_ap.execution.exit;
 if(!syle_firmware_dispatch_receipt(&info,firmware_vm.selected_ap,firmware_ap.last_reason))
  return firmware_ap_failure("dispatch.snapshot",true);
 bool ok=syle_vm_ctx_dispatch_cpu_exit(firmware_vm.vm_handle,&info)==VM_EXIT_CONTINUE;
#ifdef SYLE_WINDOWS_GUEST
 win_profile_end(firmware_ap.last_reason,start);
#endif
#ifdef SYLE_NESTED_VMX
 firmware_vm.nested_current=firmware_vm.nested;
#endif
 return ok||firmware_ap_failure("dispatch.vm_router",true);
}
extern "C" bool firmware_ap_burst_collect(unsigned vector){return firmware_ap_collect_exit(FW_AP_RUN(),vector);}
extern "C" bool firmware_ap_burst_dispatch(void){return firmware_ap_dispatch_entry();}
extern "C" bool firmware_ap_burst_failure(const char *step,bool current_exit){return firmware_ap_failure(step,current_exit);}
extern "C" bool firmware_ap_burst_update(void){
#ifdef SYLE_RUNTIME_SMP
 return firmware_ap_tsc_update();
#else
 return true;
#endif
}
extern "C" bool firmware_ap_burst_stopping(void){
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
 return firmware_vm.platform_control.reboot||firmware_vm.devices->state->pci.pm.poweroff;
#else
 return false;
#endif
}
extern "C" bool firmware_ap_burst_nested(void){
#ifdef SYLE_NESTED_VMX
 return firmware_vm.nested_enabled&&firmware_vm.nested[firmware_vm.selected_ap].vmcs.active;
#else
 return false;
#endif
}
extern "C" bool firmware_ap_burst_clock(uint64_t *value){
#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_RUNTIME_SMP)
 struct lhc_sample sample;
 if(!ap_reference(&sample))return false;
 *value=sample.tsc;
 return true;
#else
 (void)value;
 return false;
#endif
}
extern "C" bool firmware_ap_dispatch_burst(bool collected,unsigned vector){
 const struct syle_mach_profile *build=syle_mach_active_profile();
 return syle_ap_run_burst(firmware_vm.vm_handle,&firmware_ap,&firmware_vm.smp.handoff,FW_CPU_COUNT,
   &firmware_vm.bsp.firmware_apic.reference,
#ifdef SYLE_RUNTIME_SMP
   &firmware_vm.smp.scaled_ap_slots,
#else
   NULL,
#endif
   build->win_guest_policy,build->runtime_smp,collected,vector);
}
extern "C" bool firmware_ap_sample(void){
 return ft100_sample(&firmware_ap.timer.timer,firmware_vm.bsp.firmware_apic.epoch,firmware_vm.bsp.firmware_apic.reference,0)==FT100_OK;
}
extern "C" bool firmware_ap_select_entry(unsigned id){
 firmware_vm.selected_ap=id;
 return FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page);
}
extern "C" void firmware_ap_restore_bsp(void){
 if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
}
extern "C" void firmware_ap_trace_enter(unsigned id){
 (void)id;
#ifdef SYLE_TRACE_L1_LATENCY
 l1_latency_slot(id,true,false,firmware_vm.bsp.firmware_apic.reference);
#endif
}
extern "C" bool firmware_ap_trace_leave(unsigned id){
 (void)id;
#ifdef SYLE_TRACE_L1_LATENCY
 if(l1_latency[id].active){
  struct lhc_sample sample;
  if(!clock_source.sample(clock_source.ctx,&sample))return false;
  l1_latency_slot(id,false,firmware_ap.runnable,sample.tsc);
 }
#endif
 return true;
}
static bool firmware_ap_step(void){
#ifdef SYLE_NESTED_VMX
 const struct vmx_nested_glue glue=nested_glue();
 return syle_ap_step_native(firmware_vm.selected_ap,&glue);
#else
 return syle_ap_step_native(firmware_vm.selected_ap,NULL);
#endif
}
#if defined(SYLE_HOST_PARALLEL) && !defined(SYLE_RUNTIME_PARALLEL)
extern "C" void firmware_ap_group_set_id(unsigned id){firmware_vm.selected_ap=id;}
extern "C" void firmware_ap_group_run(uint64_t low,uint64_t high,enum lvs_result *bsp){
 syle_rp_l1_group_run(&firmware_vm,FW_CPU_COUNT,((__uint128_t)high<<64)|low,bsp,fmp_run_group_local);
}
extern "C" bool firmware_ap_group_collect(unsigned id,unsigned vector){
 return firmware_ap_collect_exit(host_pool.aps[id-1].run,vector);
}
extern "C" void firmware_ap_group_trace(const unsigned *vectors){
#ifdef SYLE_TRACE_WINDOWS_IPI
 if(win_post_receipt_group){
  unsigned accepted=0;
  bool overlap=false;
  for(unsigned id=1;id<FW_CPU_COUNT;id++){
   if(!vectors[id])continue;
   accepted++;
   for(unsigned peer=1;peer<id;peer++){
    uint64_t a=host_pool.aps[id-1].tsc_uncertainty,b=host_pool.aps[peer-1].tsc_uncertainty;
    if(vectors[peer]&&a<=UINT64_MAX-b&&
       fmp_overlap(&firmware_vm.aps[id-1].execution.native,&firmware_vm.aps[peer-1].execution.native,a+b))overlap=true;
   }
  }
  win_ipi_profile.groups[accepted]++;
  if(overlap)win_ipi_profile.overlapping++;
 }
#else
 (void)vectors;
#endif
}
static bool firmware_ap_group(fmp_cpu_mask mask,enum lvs_result *bsp_outcome){
 return syle_ap_group_native(FW_CPU_COUNT,(uint64_t)mask,(uint64_t)(mask>>64),bsp_outcome);
}
#endif
#ifdef SYLE_HOST_PARALLEL
#undef log_text
#undef log_hex
static_assert(1+HOST_AP_LIMIT<=SYLE_RP_MAX_OWNERS,"runtime parallel owner capacity");


#ifdef SYLE_RUNTIME_PARALLEL
extern "C" bool syle_ap_resume_suspended(unsigned id,bool *keep){
#ifdef SYLE_NESTED_VMX
 if(firmware_vm.nested_enabled&&firmware_vm.nested[id].entry.suspended){
  firmware_vm.selected_ap=id;
  if(!firmware_ap_step())return false;
  /* This lane already consumed a nested slice; let the next round pick
   * ordinary AP work, even if the nested continuation has just finished. */
  *keep=false;
  firmware_vm.selected_ap=1;
 }
#else
 (void)id;(void)keep;
#endif
 return true;
}
extern "C" void syle_ap_trace_group_slot(unsigned id,bool entering,bool runnable,uint64_t now){
#ifdef SYLE_TRACE_L1_LATENCY
 l1_latency_slot(id,entering,runnable,now);
#else
 (void)id;(void)entering;(void)runnable;(void)now;
#endif
}
extern "C" bool syle_ap_reference_sample(uint64_t *tsc){
 struct lhc_sample sample;
 if(!clock_source.sample(clock_source.ctx,&sample))return false;
 *tsc=sample.tsc;
 return true;
}
extern "C" bool syle_ap_prime_lane(unsigned owner,unsigned id,unsigned *vector){
 firmware_vm.selected_ap=id;
 if(!firmware_ap_sample()||!FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page))return false;
 if(owner&&host_pool.aps[owner-1].entry_write_count)fatal();
 host_pool.stage_entry=owner!=0;
 bool ok=firmware_ap_prepare_entry(vector)&&firmware_ap_tsc_update();
 host_pool.stage_entry=false;
 if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
 if(!ok)return false;
 if(firmware_ap.tsc_sequence)firmware_vm.smp.scaled_ap_slots++;
 return true;
}
extern "C" enum lvs_result syle_ap_enter_group_bsp(void){
 return firmware_run_cpu(0,0,&firmware_vm.bsp.state,&firmware_vm.bsp.state_ops,0,0);
}
extern "C" bool syle_ap_enter_lane_zero(unsigned id,enum lvs_result *outcome){
 firmware_vm.selected_ap=id;
 if(!FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page))fatal();
 *outcome=firmware_run_cpu(id,0,&firmware_ap.execution.state,&firmware_ap.execution.state_ops,0,0);
 if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
 return true;
}
extern "C" bool syle_ap_settle_lane(unsigned id,enum lvs_result outcome,unsigned vector){
 firmware_vm.selected_ap=id;
 if(!FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page))return false;
 bool ok=firmware_ap_collect_exit(outcome,vector);
 if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
 return ok;
}
static bool ap_pub_dispatch_cb(void *c){(void)c;return firmware_ap_dispatch_entry();}
static bool ap_pub_tsc_cb(void *c){(void)c;return firmware_ap_tsc_update();}
static bool ap_pub_prep_cb(void *c,unsigned *v){(void)c;return firmware_ap_prepare_entry(v);}
static enum lvs_result ap_pub_run_cb(void *c){(void)c;return FW_AP_RUN();}
static bool ap_pub_collect_cb(void *c,enum lvs_result r,unsigned v){(void)c;return firmware_ap_collect_exit(r,v);}
extern "C" bool syle_ap_publish_lane(unsigned id){
 struct firmware_ap_cpu *ap=&firmware_vm.aps[id-1];
 struct syle_ap_publish_lane_ops ops{};
 ops.selected_ap=&firmware_vm.selected_ap;
 ops.bsp_page=host_pool.bsp.host.vmcs.page;
 ops.ap_page=ap->page;
 ops.cpu_count=FW_CPU_COUNT;
#ifdef SYLE_NESTED_VMX
 ops.nested_enabled=firmware_vm.nested_enabled;
 ops.is_nested_register_exit=linux_nested_register_exit;
#endif
 ops.ap_runnable=&ap->runnable;
 ops.ap_last_reason=&ap->last_reason;
 ops.ap_last_operand=&ap->last_operand;
 ops.switch_page=ap_start_switch;
 ops.dispatch_entry=ap_pub_dispatch_cb;
 ops.is_clock_read_exit=linux_clock_read_exit;
 ops.tsc_update=ap_pub_tsc_cb;
 ops.prepare_entry=ap_pub_prep_cb;
 ops.run_ap=ap_pub_run_cb;
 ops.collect_exit=ap_pub_collect_cb;
 ops.rd=rd;
 ops.fatal=ap_start_restore_failed;
 return syle_ap_publish_lane_run(id,&ops);
}
static bool fmp_runtime_group(enum lvs_result *outcome){
 return syle_vm_run_ap_group(&firmware_vm,FMP_HOST_CPUS,FW_CPU_COUNT,
#ifdef SYLE_TRACE_L1_LATENCY
 true,
#else
 false,
#endif
 outcome);
}
#endif
#define log_text observation_text
#define log_hex observation_hex
#endif
#endif

#endif /* SYLE_HV_RUNTIME_SMP_RUNTIME_HPP */
