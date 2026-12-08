#ifndef SYLE_HV_RUNTIME_FIRMWARE_ENTRY_HPP
#define SYLE_HV_RUNTIME_FIRMWARE_ENTRY_HPP

/* Display/power menu, managed lifecycle entry, deterministic teardown, and control_io. */

#ifdef SYLE_FIRMWARE_GRAPHICS
extern "C" {
#include "../firmware_display.h"
}
#endif
#ifdef SYLE_NESTED_VMX
static void nested_irq0_report(void){
 syle_report_nested_irq0(firmware_vm.nested_current->irq0_cost.samples,
  firmware_vm.nested_current->irq0_cost.elapsed,
  firmware_vm.nested_current->irq0_cost.over_period,
  firmware_vm.nested_current->irq0_cost.ops_total);
}
#endif
#include "../../hvpp/vm/guest_control.h"
extern "C" {
#include "../core/instance.h"
}
extern "C" {
#include "../../include/syle/host_context.h"
}
#ifdef SYLE_FIRMWARE_PERSISTENT
extern "C" {
#include "../../include/syle/host_dma.h"
}
#endif

#ifdef SYLE_BOOT_PERF
static bool persistent_checkpoint(void *context){(void)context;return host_log_checkpoint();}
static bool persistent_job_irq(void *context,bool level){return persistent_irq(static_cast<struct firmware_vm *>(context),level);}
static uint64_t persistent_job_clock(void *context){(void)context;return fmp_tsc();}
static void persistent_shutdown_flushed(void *context){(void)context;log_text("FMG.S5_DISK_FLUSHED\n");}
static void persistent_job(void *context){
 struct firmware_block_work_ops ops{};
 ops.context=context;
 ops.checkpoint=persistent_checkpoint;
 ops.irq=persistent_job_irq;
 ops.clock=persistent_job_clock;
 ops.shutdown_flushed=persistent_shutdown_flushed;
 syle_persistent_job(static_cast<struct firmware_vm *>(context),&ops);
}
/* The coordinator lends scalar receipts to the diagnostic module. */
static uint64_t diag_generation(void){return firmware_vm.control.generation;}
static bool diag_sample(uint64_t *ticks){
 struct lhc_sample s;
 if(!clock_source.sample||!clock_source.sample(clock_source.ctx,&s)||s.epoch!=firmware_vm.bsp.firmware_apic.epoch)return false;
 *ticks=s.tsc;return true;
}
static void perf_early_mark(const char *stage){
 perf_mark(stage);
 if(firmware_vm.devices->backing.usb)host_log_checkpoint();
}
static void perf_usb_commands(void){
 host_block_report_cost(&firmware_vm.devices->backing,firmware_vm.control.generation,fmp_tsc());
}
static bool diag_usb_writes(uint64_t *n){return host_block_write_commands(&firmware_vm.devices->backing,n);}
extern "C" uint64_t krnl_log_base(void);
extern "C" const char *krnl_log_buffer(size_t *);
#ifdef SYLE_NESTED_VMX
static bool diag_nested_rip(uint64_t *rip){
 uint64_t l1=host_pool.bsp.host.vmcs.page,l2=firmware_vm.nested[0].cpu.page;
 if(!FW_SWITCH(l1,l2))return false;
 bool ok=rd(0x681e,rip);
 if(!FW_SWITCH(l2,l1))fatal();
 return ok;
}
#endif
#ifdef SYLE_TRACE_E1_CR8
static void diag_trace_stall(uint64_t rip){
 uint64_t sp;
 if(e1_trace.core.sequence&&rd(0x681c,&sp))
  e1_report(e1_trace.core.active?"stall_before_return":"stall_after_return",rip,sp);
}
#endif
#ifdef SYLE_TRACE_DISPLAY
static struct fmm_memory diag_display_view(uint64_t root){
 struct fmm_memory m{};
 m.memory=firmware_vm.memory;m.cr0=0x80050033;m.cr3=root;m.cr4=0x620;m.efer=0xd01;
 m.cs_ar=0xa09b;m.cs_selector=0x10;
 return m;
}
static bool diag_display_read(uint64_t root,uint64_t va,void *dst,unsigned size){
 const struct fmm_memory m=diag_display_view(root);
 while(size){
  uint64_t gpa;unsigned chunk=4096-(unsigned)(va&4095);
  if(chunk>size)chunk=size;
  if(!fmm_translate(&m,va,FMM_READ,&gpa)||!fwm_read_ram(m.memory,gpa,dst,chunk))return false;
  va+=chunk;dst=(uint8_t *)dst+chunk;size-=chunk;
 }
 return true;
}
static bool diag_display_translate(uint64_t root,uint64_t va,uint64_t *gpa){
 const struct fmm_memory m=diag_display_view(root);return fmm_translate(&m,va,FMM_READ,gpa);
}
#endif
static void diag_watch_snapshot(struct syle_diag_watch_view *out){
 const struct guest_apic *apic=&firmware_vm.bsp.firmware_apic.device.apic;
#ifdef SYLE_GUEST_SMP
 if(firmware_vm.smp.handoff)apic=&firmware_vm.bsp.lapic;
#endif
 if(firmware_vm.interrupts.active)apic=&firmware_vm.bsp.lapic;
 const struct pic_master_04 *pic=&firmware_vm.devices->state->legacy.master;
 syle_girq_watch_snapshot(apic,pic->irr,pic->imr,firmware_vm.bsp.halt.halted,firmware_vm.bsp.legacy_pic.window,
#ifdef SYLE_RUNTIME_SMP
  true,firmware_vm.bsp_halted,
#else
  false,false,
#endif
#ifdef SYLE_NESTED_VMX
  firmware_vm.nested_enabled&&firmware_vm.nested[0].entry.suspended,
  firmware_vm.nested[0].entry.halted,firmware_vm.nested[0].entry.halt_if,
#else
  false,false,false,
#endif
  out);
}
static void diag_bind_perf(void){
 struct syle_diag_perf_ops ops{};
 ops.tsc=fmp_tsc;
 ops.generation=diag_generation;
 ops.wait_ticks=fmp_wait_ticks;
 ops.log_base=krnl_log_base;
 ops.log_buffer=krnl_log_buffer;
 ops.sample=diag_sample;
 ops.read=rd;
 ops.fetch=io_instruction_fetch;
 ops.usb_report=perf_usb_commands;
 ops.usb_writes=diag_usb_writes;
#ifdef SYLE_NESTED_VMX
 ops.nested_rip=diag_nested_rip;
#endif
#ifdef SYLE_TRACE_E1_CR8
 ops.trace_stall=diag_trace_stall;
#endif
#ifdef SYLE_TRACE_DISPLAY
 ops.display_read=diag_display_read;
 ops.display_translate=diag_display_translate;
#endif
 syle_diag_set_perf(ops,true);
}
static void perf_begin(void){
 syle_diag_perf_begin();
#ifdef SYLE_TRACE_E1_CR8
 e1_trace=(__typeof__(e1_trace)){};
#endif
 firmware_vm.devices->state->block_work.ticks=0;firmware_vm.devices->state->block_work.max_ticks=0;
 perf_early_mark("vm_create");
}
static void perf_poll(void){
 const struct fdp_stats d=firmware_display_stats();
 struct vm_device_state *state=firmware_vm.devices->state;
 const firmware_disk_device *disk=firmware_vm.devices->disk;
 struct syle_diag_poll_view v{};
 v.display={d.frames,d.source_gpa,d.source_generation,d.last_hash,d.present_ticks,d.lit_pixels,d.frame_pixels};
 v.ref=firmware_vm.bsp.firmware_apic.reference;
 v.exits=fmg_observed;
 v.reason=fmg_reason;
 v.bsp_guest_ticks=win_round[0].guest;
 v.ramfb_gpa=state->firmware_config.graphics.config.address;
 v.ramfb_generation=state->firmware_config.graphics.configurations;
 v.key_reads=state->ps2.key_reads;
 v.last_key_ref=state->ps2.last_key_ref;
 v.read_ticks=disk?disk->read_ticks:0;
 v.write_ticks=disk?disk->write_ticks:0;
 v.flush_ticks=disk?disk->flush_ticks:0;
 v.disk_reads=disk?disk->reads:0;
 v.disk_writes=disk?disk->writes:0;
 v.disk_writeback=disk?disk->backend.writeback:0;
 v.disk_flushes=disk?disk->flushes:0;
 v.disk_ticks=state->block_work.ticks;
 v.max_notify_ticks=state->block_work.max_ticks;
 v.vcpus=FW_CPU_COUNT;
 v.irq_active=firmware_vm.interrupts.active;
 v.key_ready=state->ps2.key_ready;
 v.checkpoint_failed=state->block_work.checkpoint_failed;
#ifdef SYLE_TRACE_DISPLAY
 v.trace_display=true;
 v.lstar=firmware_vm.bsp.state.guest.msr[1];
#endif
#ifdef SYLE_TRACE_E1_CR8
 v.e1_enabled=true;
 v.e1_active=e1_trace.core.active;
 v.e1_sequence=e1_trace.core.sequence;
#endif
 bool dump=syle_diag_poll(&v,diag_watch_snapshot);
 if(v.checkpoint_failed)state->block_work.checkpoint_failed=false;
 if(dump&&firmware_vm.devices->backing.usb)state->block_work.checkpoint_pending=true;
}
#endif

static void fmg_emit(uint8_t b){
 if(!firmware_control_emit(&firmware_vm.control,b))fmg_io_failed=true;
}
static bool fmg_input_peek_cb(void *c,uint8_t *b){return firmware_control_peek(&((struct firmware_vm*)c)->control,b);}
static bool fmg_input_legacy_cb(void *c,uint8_t b,bool *acc){return lpd_send(&((struct firmware_vm*)c)->devices->state->legacy,b,acc);}
static bool fmg_input_console_cb(void *c,uint8_t b){return fcon_receive(&((struct firmware_vm*)c)->devices->state->console,b);}
static void fmg_input_consume_cb(void *c){firmware_control_consume(&((struct firmware_vm*)c)->control);}
static bool fmg_input(struct firmware_vm *vm){
 (void)disk_input; /* The managed profile never consumes the host serial port. */
 struct syle_ldr_input_ops ops{};
 ops.ctx=vm;
 ops.legacy_pic_active=vm->bsp.legacy_pic.active;
 ops.legacy_uart_busy=vm->devices->state->legacy.uart.uart.rc!=0;
 ops.console_ready=vm->devices->state->console.command!=0&&!vm->devices->state->console.uart.rc&&!(vm->devices->state->console.uart.mcr&16);
 ops.peek=fmg_input_peek_cb;
 ops.send_legacy=fmg_input_legacy_cb;
 ops.send_console=fmg_input_console_cb;
 ops.consume=fmg_input_consume_cb;
 return syle_ldr_managed_input(&ops);
}
static bool fmg_enter(struct host_context *s){
 if(!host_context_enter(s))fatal();
#ifdef SYLE_HOST_PARALLEL
 if(!FW_QUIESCENT())fatal();
#endif
 return true;
}
static void fmg_leave(struct host_context*s){if(!host_context_leave(s))fatal();}
/* Diagnostics follow the selected execution owner, including an AP or L2.
 * A retained VMXON session alone does not provide readable VMCS fields. */
static bool fmg_vmcs_selected(void){
 return syle_hv_host_pool_vmcs_selected(&host_pool,FW_CPU_COUNT);
}
#ifdef SYLE_WINDOWS_GUEST
/* Inspect a stopped Windows queue before teardown. Read only ring metadata
 * and the request header, even when the transport has revoked its adapter. */
static void fmg_windows_queue_failure(void){
 syle_report_disk_queue_failure(firmware_vm.memory,firmware_vm.devices->disk->pfn,
  firmware_vm.devices->disk->bar,firmware_vm.devices->disk->failed,
  firmware_vm.devices->disk->backend.failure_line,firmware_vm.devices->disk_ram.active,
  firmware_vm.devices->disk->backend.index,fmg_vmcs_selected(),rd);
}
#endif
#ifdef SYLE_KERNEL_DEBUG
static bool fmg_debug_read_entry(uint64_t gpa,uint64_t *entry){
 return fwm_read_ram(firmware_vm.memory,gpa,entry,sizeof *entry);
}
#ifdef SYLE_DEBUG_L1_PF
static struct {
 unsigned id;
 uint64_t address,error;
 const struct lvn_context *cpu;
} pf_stop;
static void fmg_debug_pf_snapshot(void){
 syle_report_debug_pf_snapshot(pf_stop.id,pf_stop.address,pf_stop.error,pf_stop.cpu->gpr,rd);
}
static void fmg_debug_pf_stop(unsigned id,struct firmware_vcpu_execution *vcpu,uint64_t address,uint64_t error){
 host_debug_pf_hit();
 pf_stop=(__typeof__(pf_stop)){id,address,error,&vcpu->native};
 host_debug_stop("L1 kernel read page fault",fmg_debug_pf_snapshot,fmg_debug_read_entry);
 pf_stop.cpu=0;
}
static bool debug_pf_exit(unsigned id,struct firmware_vcpu_execution *vcpu,uint64_t address){
 const struct syle_debug_pf_ops ops={rd,pic_write,host_debug_pf_armed,fmg_debug_pf_stop};
 return syle_debug_pf_exit(id,vcpu,address,&ops);
}
#endif
static unsigned fmg_debug_failure_line;
static void fmg_debug_failed_step(void){
 syle_report_debug_failed_step(fmg_debug_failure_line,fmg_reason,fmg_vmcs_selected(),rd);
}
#ifdef SYLE_KERNEL_DEBUG_NESTED
static void fmg_debug_trace_cr0(struct nested_l1_context *ctx,bool entering){
 syle_report_debug_trace_cr0((unsigned)(ctx-firmware_vm.nested),entering,ctx->debug_cr0_exit-1,
  ctx->entry.qualification,ctx->l1_native->gpr[0],ctx->l1_native->gpr[2],ctx->l1_native->gpr[3],rd);
}
static void fmg_debug_nested_exit(void){
 const struct nested_l1_context *ctx=firmware_vm.nested_current;
 syle_report_debug_nested_exit((unsigned)(ctx-firmware_vm.nested),ctx->entry.reason,
  ctx->entry.qualification,(uint32_t)ctx->l1_native->gpr[2],rd);
}
#endif
#endif
extern "C" void firmware_save_crash_log(void);
static void fmg_dump_failure_log(void){
 if(host_log_failure_checkpoint())return;
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 firmware_save_crash_log();
#endif
}
#ifdef SYLE_BOOT_PERF
static void fmg_disk_backing_report_cb(void *c){host_block_report_failure(static_cast<const struct host_block_binding *>(c));}
#endif
static int fmg_failed_step(struct firmware_vm *vm,unsigned line){
 extern void log_output_mode(unsigned);
 log_output_mode(0);
 vm->control.failed=true;syle_diag_set_quiet(false);
#ifdef SYLE_NESTED_VMX
 for(unsigned i=0;vm->nested_enabled&&i<FW_CPU_COUNT;i++){
  const struct nested_l1_context *ctx=&vm->nested[i];
  /* Reflection can consume the prepared entry before host-state checks fail. */
  if(!ctx->vmcs.prepared&&!(ctx==vm->nested_current&&ctx->entry.stage&&
     (fmg_reason==20||fmg_reason==24)))continue;
  const struct syle_nested_failure_view view={
   i,ctx->entry.walk_status,ctx->entry.fill_status,ctx->entry.attempt,ctx->entry.vectoring,
   ctx->entry.exit_rip,ctx->entry.stage,ctx->entry.field,ctx->entry.en,ctx->entry.sec,
   ctx->entry.event,ctx->entry.rip,ctx->entry.link,ctx->entry.eptp12,ctx->entry.entry_count,
   ctx->entry.exit_count,ctx->entry.store_count,ctx->entry.guest_cr0,ctx->entry.guest_cr3,
   ctx->entry.guest_cr4,ctx->entry.entered,ctx->entry.reason,ctx->entry.qualification,
   ctx->entry.gpa,ctx->entry.vm_instruction_error,
  };
  syle_report_nested_failure_cpu(&view);
 }
 if(vm->nested_enabled){log_text("NESTED.last_field=");log_hex(vm->nested_current->last_field);log_text("\n");}
#endif
#ifdef SYLE_GUEST_SMP
 {
  struct syle_smp_failure_view sv{};
  sv.svr_changes=firmware_vm.smp.svr_changes;
  sv.bsp_svr=vm->bsp.lapic.irq.svr;
  sv.legacy_pic_active=vm->bsp.legacy_pic.active;
  sv.log_ap_msr=syle_mach_active_profile()->win_guest_policy;
  sv.selected_ap=firmware_vm.selected_ap;
  sv.ap_msr=(uint32_t)firmware_ap.execution.native.gpr[2];
  sv.ap_entries=firmware_ap.entries;
  sv.ap_starts=firmware_ap.starts;
  sv.ap_reason=firmware_ap.last_reason;
  sv.ap_rip=firmware_ap.last_rip;
  sv.ap_qual=firmware_ap.last_qual;
  sv.ap_cr0=firmware_ap.execution.mode.cr0;
  sv.ap_cr4=firmware_ap.execution.mode.cr4;
  sv.ap_efer=firmware_ap.execution.mode.efer;
  sv.ap_operand=firmware_ap.last_operand;
  sv.ap_mmio_value=firmware_ap.mmio_value;
  sv.icr_low=firmware_vm.smp.icr_low;
  syle_report_smp_failure(&sv);
 }
#endif
#ifdef SYLE_WINDOWS_GUEST
 if(firmware_vm.devices->disk->failed||fmg_reason==30)fmg_windows_queue_failure();
 {
  struct syle_guest_failure_view gv{};
  gv.reason=fmg_reason;
  gv.irq_handoff=firmware_vm.interrupts.active;
  gv.disk_bar=firmware_vm.devices->disk->bar;
  gv.disk_pfn=firmware_vm.devices->disk->pfn;
  gv.disk_command=firmware_vm.devices->disk->command;
  gv.disk_status=firmware_vm.devices->disk->status;
  gv.cmos_index=vm->devices->state->rtc.rtc.index;
  gv.ioapic_selector=firmware_vm.devices->state->ioapic.io.selector;
  gv.timer_masked=vm->bsp.irq_session.owner.masked;
  gv.timer_pending=vm->bsp.irq_session.owner.pending;
  gv.timer_isr=vm->bsp.irq_session.owner.in_service;
  gv.hpet_irq_enabled=vm->devices->state->hpet.irq.enabled;
  gv.irq_staged=firmware_vm.interrupts.staged;
  gv.irq_accepted=firmware_vm.interrupts.accepted;
  gv.lapic_eois=firmware_vm.interrupts.eois;
  gv.rax=vm->bsp.native.gpr[0];
  gv.rdx=vm->bsp.native.gpr[3];
  gv.rd=rd;
  syle_report_guest_failure(&gv);
 }
#endif
 {
#ifdef SYLE_GUEST_SMP
  const bool show_rsi=true;
#else
  const bool show_rsi=false;
#endif
#ifdef SYLE_WINDOWS_GUEST
  const bool ext_vmcs=true;
#else
  const bool ext_vmcs=false;
#endif
  syle_report_step_failure_core(vm->control.generation,line,fmg_observed,fmg_reason,
   vm->bsp.native.gpr,fmg_vmcs_selected(),show_rsi,ext_vmcs,firmware_vm.bsp.mode.cr4,
   rd,io_instruction_fetch,vcpu_reg_read);
 }
#ifdef SYLE_BOOT_PERF
 if(firmware_vm.devices->disk->failed){
  syle_report_disk_failed(vm->devices->state->block_work.failure,
   firmware_vm.devices->disk->backend.failure_line,
   firmware_vm.devices->disk->backend.index,
   fmg_disk_backing_report_cb,&firmware_vm.devices->backing);
 }
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
 #ifdef SYLE_GUEST_SMP
 /* Keep the failing AP context at the tail, after the BSP dump, so both
  * the screen and the bounded EFI fallback retain the actual failure. */
 if(firmware_ap.failure_step){
  syle_report_ap_failure_tail(firmware_ap.failure_step,firmware_vm.selected_ap,
   firmware_ap.failure_current_exit,firmware_ap.last_reason,firmware_ap.last_rip,
   firmware_ap.last_qual,firmware_ap.execution.native.gpr);
 }
 #endif
 #ifdef SYLE_WINDOWS_GUEST
 pci_pt_failure_tail();
 #endif
 fmg_dump_failure_log();
#endif
#ifdef SYLE_KERNEL_DEBUG
 fmg_debug_failure_line=line;
 host_debug_stop("managed VM step failed",fmg_debug_failed_step,fmg_debug_read_entry);
#endif
 return 1;
}
static bool fmg_snapshot(void *ctx,uint64_t *out){
 const struct syle_machine_host host=fmg_machine_host();
 return syle_machine_snapshot(&host,static_cast<struct firmware_vm *>(ctx),out);
}
static void fmg_fresh_domain(struct firmware_vm *vm){
#define ZERO(x) x=(__typeof__(x)){}
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_FIRMWARE_PERSISTENT)
 ZERO(pci_pt_failure);
#endif
#if defined(SYLE_GUEST_SMP) || defined(SYLE_WINDOWS_GUEST)
#ifdef SYLE_WINDOWS_GUEST
#ifdef SYLE_WINDOWS_EXIT_PROFILE
#ifdef SYLE_HOST_PARALLEL
#ifdef SYLE_TRACE_WINDOWS_IPI
 ZERO(win_ipi_profile);win_post_receipt_group=false;
 for(unsigned id=0;id<FW_CPU_CAPACITY;id++)
  for(unsigned v=0;v<256;v++)win_pending_ipi[id][v]=0;
#endif
 syle_msr_bitmap_reset();win_slice=0;
 for(unsigned i=0;i<FW_CPU_CAPACITY;i++)ZERO(win_round[i]);
 fmp_reset_wait();
#endif
 ZERO(win_bsp_tsc);ZERO(win_exit_profile[0]);ZERO(win_exit_profile[1]);
#endif
 win_ps2_reset();win_irq_reset();
#endif
#endif
#ifdef SYLE_TRACE_L1_LATENCY
 for(unsigned id=0;id<FW_CPU_COUNT;id++)ZERO(l1_latency[id]);
#endif
#ifdef SYLE_NESTED_VMX
 ZERO(vm->nested_current->irq0_cost);
#endif
#ifdef SYLE_TRACE_L2_CLOCK
 nested_clock_log.count=0;
 ZERO(nested_timer_counters[0]);ZERO(nested_timer_counters[1]);
#endif
 bool retain=false;
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 retain=win_warm_restart;
#endif
 syle_machine_fresh_domain(vm,retain);
 halt_supported=false;ZERO(cpu);ZERO(clock_source);
 syle_diag_reset();
 fmg_observed=fmg_reason=0;fmg_io_failed=false;
#undef ZERO
}
/* These checks consume the existing native teardown state. The C++ owner
 * never interprets a destructor, a timeout or a software pause as proof that
 * VMCS/EPT/DMA users detached. Caller holds fmg_enter's stopped-owner cut. */
/* Executed on the controller with interrupts/entry submission excluded.
 * A selected AP may have exited; selection alone does not mean it is running. */
static bool fmg_sync_controller(void *ctx){
 (void)ctx;
#ifdef SYLE_HOST_PARALLEL
 return host_pool.count&&host_pool.count<=sizeof(host_pool.aps)/sizeof(host_pool.aps[0])+1&&
        host_pool.bsp_id==fmp_lapic_id();
#else
 return FW_QUIESCENT();
#endif
}
#ifdef SYLE_HOST_PARALLEL
static bool fmg_sync_host_ap(void *ctx,unsigned i){
 (void)ctx;
 return fmp_idle(&host_pool.aps[i])&&!fmp_faulted(&host_pool.aps[i]);
}
#endif
static struct syle_machine_sync fmg_sync(void){
 struct syle_machine_sync _ret{};
 _ret.vm=&firmware_vm;
 _ret.armed_rip=lvn_armed_rip;
 _ret.controller=fmg_sync_controller;
#ifdef SYLE_HOST_PARALLEL
 _ret.host_aps=FMP_HOST_CPUS-1;
 _ret.host_ap_ready=fmg_sync_host_ap;
#endif
#ifdef SYLE_GUEST_SMP
 _ret.guest_aps=FW_CPU_COUNT-1;
#endif
 return _ret;
}
static bool fmg_reserve(void *ctx,uint64_t profile,bool *retain,uint64_t *baseline){
 auto *vm=static_cast<struct firmware_vm *>(ctx);
 struct syle_machine_reserve ops{};
 ops.host=fmg_machine_host();
 ops.sync=fmg_sync();
 ops.resources_ready=&host_pool.resources.resources_ready;
 ops.memory_layout_size=sizeof(struct firmware_memory);
 ops.disk_layout_size=sizeof(firmware_disk_device);
 ops.fresh=fmg_fresh_domain;
 ops.vcpu_default=SYLE_GUEST_VCPU_COUNT;
 ops.vcpu_capacity=FW_CPU_CAPACITY;
#ifdef SYLE_FIRMWARE_PERSISTENT
 ops.pt_active=pci_pt_active;
 ops.dma_active=host_dma_active;
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 ops.quiesce_dma=pci_pt_quiesce_restart;
#endif
#endif
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 ops.host_vcpus=FMP_HOST_CPUS;
#endif
#ifdef SYLE_NESTED_VMX
 ops.nested_capacity=NESTED_L1_CPUS;
#endif
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
 ops.retain=win_warm_restart;
#endif
#ifdef SYLE_FIRMWARE_GRAPHICS
 ops.display_reset=firmware_display_reset;
#endif
 return syle_machine_reserve_runtime(vm,profile,retain,baseline,&ops);
}
static void fmg_prepare_failed(void *ctx){
 (void)ctx;
 syle_report_create_failed(host_pool.bsp.host.open_stage);
 fmg_dump_failure_log();
}
#ifdef SYLE_BOOT_PERF
static void fmg_prepare_started(void *ctx){
 (void)ctx;
 perf_begin();
}
#endif
static bool fmg_activate(void *ctx){
 struct syle_firmware_activate_ops ops{};
 ops.prepare=fmg_build_runtime;
 ops.failed=fmg_prepare_failed;
 ops.clock=&clock_source;
 return syle_firmware_activate(static_cast<struct firmware_vm *>(ctx),&ops);
}
static void fmg_prepare_complete(void *ctx){
 const auto *vm=static_cast<const struct firmware_vm *>(ctx);
 syle_report_create_complete(vm->control.generation,host_pool.bsp.host.vmcs.page,
  vm->memory->eptp,pmm_get_stats().allocated_pages-vm->control.baseline_pages);
 host_log_checkpoint();
}
namespace {
extern struct syle_uefi_control_io control_io;
extern const struct syle_machine_control machine_control;
}
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
static bool menu_mouse_down;
extern "C" int firmware_power_menu_key(void){
 return syle_machine_power_menu_key(&machine_control,syle_ps2_host_in,&menu_mouse_down);
}
#endif
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
extern "C" void log_output_mode(unsigned);
static void fmg_reboot_host(void){syle_machine_reboot_host_cf9(true);}
#endif
static int fmg_start(void *ctx){
 if(ctx!=&firmware_vm)return 1;
 static struct syle_firmware_start_state state;
 struct syle_firmware_start_io ops{};
 ops.safe=safe;
 ops.log=log_text;
 ops.hex=log_hex;
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 ops.power_menu=syle_mach_active_profile()->s5_menu;
 ops.restart_host=win_restart_host;
 ops.mouse_down=&menu_mouse_down;
 ops.quiesce_restart=pci_pt_quiesce_restart;
 ops.display_revoke=firmware_display_revoke;
 ops.output_mode=log_output_mode;
 ops.ps2_in=syle_ps2_host_in;
 ops.ps2_out=syle_ps2_host_out;
 ops.reboot_host=fmg_reboot_host;
#ifdef SYLE_BOOT_PERF
 ops.boot_perf=true;
 ops.block_job=persistent_job;
 ops.usb_commands=perf_usb_commands;
#endif
#endif
#ifdef SYLE_RUNTIME_SMP
 ops.runtime_smp=true;
 ops.vcpu_count=FW_CPU_COUNT;
#endif
#ifdef SYLE_FIRMWARE_GRAPHICS
 ops.display=firmware_display_present;
#endif
#ifdef SYLE_BOOT_PERF
 ops.poll=perf_poll;
#endif
 return syle_machine_start(&machine_control,&state,&ops);
}
#ifdef SYLE_FAST_REFERENCE
static uint64_t fmg_release_ref_reads;
#endif
#ifdef SYLE_RUNTIME_SMP
static void fmg_detach_smp_clock_cb(void *c){
 auto *vm=static_cast<struct firmware_vm *>(c);
 syle_report_smp_clock(vm->smp.scaled_ap_slots,vm->smp.idle_bsp_skips);
}
#endif
#ifdef SYLE_TRACE_L1_LATENCY
static void fmg_detach_l1_latency_cb(void *c){(void)c;syle_report_l1_latency(l1_latency,FW_CPU_COUNT);}
#endif
#ifdef SYLE_NESTED_VMX
static void fmg_detach_nested_cb(void *c){(void)c;nested_drop_all(false);}
#endif
#ifdef SYLE_GUEST_SMP
static bool fmg_detach_aps_host_cb(void *c){
 auto *vm=static_cast<struct firmware_vm *>(c);
#ifdef SYLE_HOST_PARALLEL
 if(!syle_rp_release_vcpus(vm->aps,FW_CPU_COUNT))return false;
 for(unsigned id=1;id<FMP_HOST_CPUS;id++)
  if(host_pool.aps[id-1].session.host.cpu.active&&!fmp_call(id,FMP_RELEASE_VMCS,0,0))return false;
#else
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  uint64_t page=vm->aps[id-1].page;
  if(page&&(!host_pool.bsp.ops.vmclear(host_pool.bsp.ops.context,page)||!release(0,page)))fatal();
  vm->aps[id-1].page=0;
 }
#endif
 return true;
}
#ifdef SYLE_WINDOWS_GUEST
static bool fmg_detach_ap_tpr_cb(void *c,unsigned id){
 auto *vm=static_cast<struct firmware_vm *>(c);return vcpu_tpr_release(&vm->aps[id-1].execution.tpr,pmm_free_page);
}
#endif
static bool fmg_detach_ap_cpu_cb(void *c,unsigned id){
 auto *vm=static_cast<struct firmware_vm *>(c);
 if(!syle::close_vmm_cpu(static_cast<syle::vmm *>(vm->vmm_owner),id,&vm->aps[id-1].execution.state))return false;
 vm->aps[id-1]=(struct firmware_ap_cpu){};
 return true;
}
static void fmg_detach_smp_reset_cb(void *c){
 auto *vm=static_cast<struct firmware_vm *>(c);vm->smp=(__typeof__(vm->smp)){};vm->selected_ap=1;
}
#endif
#ifdef SYLE_FAST_REFERENCE
static bool fmg_detach_fast_ref_cb(void *c){
 (void)c;fmg_release_ref_reads=host_pool.reference_clock.fast_reads;
 return m2_hv_ref_stop(&clock_source);
}
#endif
static bool fmg_detach_bsp_vmcs_cb(void *c){
 (void)c;return !host_pool.bsp.host.cpu.active||lvh_release_vmcs(&host_pool.bsp.host);
}
static bool fmg_detach_bsp_cpu_cb(void *c){
 auto *vm=static_cast<struct firmware_vm *>(c);return syle::close_vmm_cpu(static_cast<syle::vmm *>(vm->vmm_owner),0,&vm->bsp.state);
}
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_WINDOWS_EXIT_PROFILE) && defined(SYLE_HOST_PARALLEL)
static bool fmg_detach_msr_lists_cb(void *c){
 (void)c;return syle_msr_list_release_all(win_lists,FW_CPU_COUNT,pmm_free_page);
}
#endif
#ifdef SYLE_WINDOWS_GUEST
static bool fmg_detach_bsp_tpr_cb(void *c){
 auto *vm=static_cast<struct firmware_vm *>(c);return vcpu_tpr_release(&vm->bsp.tpr,pmm_free_page);
}
#endif
#ifdef SYLE_FIRMWARE_GRAPHICS
static void fmg_detach_gfx_cb(void *c){
 auto *vm=static_cast<struct firmware_vm *>(c);
 struct fdp_stats display=firmware_display_stats();firmware_display_revoke();
 syle_report_gfx_release(vm->control.generation,
  vm->devices->state?vm->devices->state->firmware_config.graphics.configurations:0,
  vm->devices->state?vm->devices->state->firmware_config.graphics.transfers:0,
  display.frames,display.pixels,display.last_hash,!firmware_display_stats().active);
}
#endif
static bool fmg_detach_execution(struct firmware_vm *vm){
 struct syle_machine_detach_ops ops{};
 ops.ctx=vm;
#ifdef SYLE_GUEST_SMP
 ops.vcpu_count=FW_CPU_COUNT;
#endif
#ifdef SYLE_RUNTIME_SMP
 ops.report_smp_clock=fmg_detach_smp_clock_cb;
#endif
#ifdef SYLE_TRACE_L1_LATENCY
 ops.report_l1_latency=fmg_detach_l1_latency_cb;
#endif
#ifdef SYLE_NESTED_VMX
 ops.drop_nested=fmg_detach_nested_cb;
#endif
#ifdef SYLE_GUEST_SMP
 ops.release_aps_host=fmg_detach_aps_host_cb;
#ifdef SYLE_WINDOWS_GUEST
 ops.release_ap_tpr=fmg_detach_ap_tpr_cb;
#endif
 ops.close_ap_cpu=fmg_detach_ap_cpu_cb;
 ops.reset_smp_state=fmg_detach_smp_reset_cb;
#endif
#ifdef SYLE_FAST_REFERENCE
 ops.stop_fast_reference=fmg_detach_fast_ref_cb;
#endif
 ops.release_bsp_vmcs=fmg_detach_bsp_vmcs_cb;
 ops.close_bsp_cpu=fmg_detach_bsp_cpu_cb;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_WINDOWS_EXIT_PROFILE) && defined(SYLE_HOST_PARALLEL)
 ops.release_msr_lists=fmg_detach_msr_lists_cb;
#endif
#ifdef SYLE_WINDOWS_GUEST
 ops.release_bsp_tpr=fmg_detach_bsp_tpr_cb;
#endif
#ifdef SYLE_FIRMWARE_GRAPHICS
 ops.revoke_graphics=fmg_detach_gfx_cb;
#endif
 return syle_machine_detach_execution(&ops);
}
static void fmg_released(struct firmware_vm *vm,uint64_t disk_reads,uint64_t disk_writes,uint64_t disk_flushes){
#ifdef SYLE_HOST_PARALLEL
 fmp_report();
#endif
 syle_diag_retire();
#ifdef SYLE_FAST_REFERENCE
 log_text("FMG.HOST_REFERENCE fast_reads=");log_hex(fmg_release_ref_reads);log_text("\n");
#endif
#ifdef SYLE_TRACE_L2_CLOCK
 nested_clock_report();
#endif
 struct syle_release_summary summary{};
#ifdef SYLE_WINDOWS_EXIT_PROFILE
 summary.has_win_profile=true;
 summary.hpet_exits=win_exit_profile[0].count;
 summary.hpet_ticks=win_exit_profile[0].ticks;
 summary.pause_exits=win_exit_profile[1].count;
 summary.pause_ticks=win_exit_profile[1].ticks;
#endif
 summary.generation=vm->control.generation;
 summary.baseline_pages=vm->control.baseline_pages;
 summary.after_pages=pmm_get_stats().allocated_pages;
 summary.vmx_active=host_pool.bsp.host.cpu.active;
 summary.vmxon_page=host_pool.bsp.host.cpu.page;
 summary.vmcs_page=host_pool.bsp.host.vmcs.page;
 summary.ept_released=!vm->memory->prepared;
 summary.adapter_revoked=!firmware_vm.devices->disk_ram.active;
 summary.disk_reads=disk_reads;
 summary.disk_writes=disk_writes;
 summary.disk_flushes=disk_flushes;
 summary.irq5_receipts=vm->bsp.legacy_pic.irq5_receipts;
 summary.rx_sent=vm->control.rx_sent;
 summary.rx_delivered=vm->control.rx_delivered;
 summary.tx_produced=vm->control.tx_produced;
 summary.tx_received=vm->control.tx_received;
 syle_dev_exit_context_reset(&firmware_dev_ctx);
 syle_report_release_summary(&summary);
 }
static bool fmg_host_clean(const struct firmware_vm *vm){
 return !vm->bsp.state.host_dirty&&(!host_pool.bsp.control.vmxe_changed||safe());
}
static constexpr struct syle_firmware_release_io make_release_ops() noexcept {
 struct syle_firmware_release_io r{};

#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 r.warm=&win_warm_restart;
#endif
#ifdef SYLE_BOOT_PERF
 r.block_job=persistent_job;
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
 r.pt_active=pci_pt_active;
 r.dma_active=host_dma_active;
 r.shutdown_pt=pci_pt_shutdown;
#endif
 r.log=log_text;
 return r;
}
constinit static const struct syle_firmware_release_io release_ops = make_release_ops();
static constexpr struct syle_machine_control make_machine_control() noexcept {
 struct syle_machine_control r{};

 r.vm=&firmware_vm;
 r.io=&control_io;
 r.enter=fmg_enter;
 r.leave=fmg_leave;
 r.clean=fmg_host_clean;
 r.fatal=fatal;
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 r.warm=&win_warm_restart;
#endif
 r.release=&release_ops;
 r.detach_execution=fmg_detach_execution;
 r.released=fmg_released;
 return r;
}
namespace {
constinit const struct syle_machine_control machine_control = make_machine_control();
}
extern "C" void syle_round_failure(struct firmware_vm *vm,unsigned line){(void)fmg_failed_step(vm,line);}
extern "C" bool syle_vm_irq_identity(void){return irq_identity();}
extern "C" bool syle_vm_sync_paging(struct cpu_control_state *mode){
#ifdef SYLE_WINDOWS_GUEST
 return win_sync_paging(mode);
#else
 (void)mode;return false;
#endif
}
extern "C" bool syle_vm_poll_lapic(unsigned id){
#ifdef SYLE_GUEST_SMP
 uint64_t now;return linux_lapic_poll(id,&now);
#else
 (void)id;return false;
#endif
}
extern "C" bool syle_vm_lapic_before(unsigned id,unsigned *vector){
#ifdef SYLE_GUEST_SMP
 return linux_lapic_before(id,vector);
#else
 (void)id;(void)vector;return false;
#endif
}
extern "C" bool syle_vm_lapic_accepted(unsigned id,unsigned vector){
#ifdef SYLE_GUEST_SMP
 return record_lapic_accept(id,vector);
#else
 (void)id;(void)vector;return false;
#endif
}
extern "C" bool syle_vm_invlpg(const uint64_t *gpr,uint64_t rip,uint64_t q,unsigned len,bool scaled){
#ifdef SYLE_FIRMWARE_DISK
 return disk_cpu_invlpg(gpr,rip,q,len,scaled);
#else
 (void)gpr;(void)rip;(void)q;(void)len;(void)scaled;return false;
#endif
}
static void fmg_installed(void *ctx){
 (void)ctx;diag_bind_sink();
#ifdef SYLE_BOOT_PERF
 diag_bind_perf();
#endif
 firmware_vm.selected_ap=1;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL) && !defined(SYLE_RUNTIME_SMP)
 firmware_vm.vcpu_count=0;
#else
 firmware_vm.vcpu_count=SYLE_GUEST_VCPU_COUNT;
#endif
#ifdef SYLE_NESTED_VMX
 firmware_vm.nested_current=firmware_vm.nested;
#endif
 log_text("FMG.BACKEND_INSTALLED fixed_UEFI_writable_disk_profile1\n");
}

static constexpr struct syle_uefi_control_io make_control_io() noexcept {
 struct syle_uefi_control_io r{};

 r.ctx=&firmware_vm;
 r.state=&firmware_vm.control;
 r.memory_ops=&memory_ops;
 r.bsp_native=&firmware_vm.bsp.native;
 r.bsp_host_dirty=&firmware_vm.bsp.state.host_dirty;
 r.fatal=fatal;
 r.disk_seed=&disk_bytes;
 r.entry_observed=&fmg_observed;
#if defined(SYLE_RUNTIME_SMP) || (defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL))
 r.active_vcpus=&firmware_vm.vcpu_count;
#endif
 r.nested_enabled=&firmware_vm.nested_enabled;
#ifdef SYLE_HOST_PARALLEL
 r.lane_capacity=1+HOST_AP_LIMIT;
#else
 r.lane_capacity=1;
#endif
 r.default_vcpus=SYLE_GUEST_VCPU_COUNT;
 r.installed=fmg_installed;
 r.machine=&machine_control;
 r.start=fmg_start;
#ifdef SYLE_NESTED_VMX
 r.drop_nested=nested_drop_all;
#endif
#ifdef SYLE_FIRMWARE_GRAPHICS
 r.present_final=firmware_display_present;
#endif
#ifdef SYLE_BOOT_PERF
 r.block_job=persistent_job;
#endif
 r.snapshot=fmg_snapshot;
 r.reserve=fmg_reserve;
#ifdef SYLE_BOOT_PERF
 r.prepare_started=fmg_prepare_started;
#endif
 r.activate=fmg_activate;
 r.prepare_failed=fmg_prepare_failed;
 r.prepare_complete=fmg_prepare_complete;
 return r;
}
namespace {
constinit struct syle_uefi_control_io control_io = make_control_io();
}
struct syle_uefi_control_io *syle_uefi_control_provider(void){return &control_io;}

#endif /* SYLE_HV_RUNTIME_FIRMWARE_ENTRY_HPP */
