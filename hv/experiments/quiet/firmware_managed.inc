/* End-of-translation-unit lifecycle adapter for the frozen firmware engine. */
#undef log_text
#undef log_hex
#include "../../firmware_managed.h"
#ifdef SYLE_FIRMWARE_GRAPHICS
#include "../../firmware_display.h"
#endif
#ifdef SYLE_NESTED_VMX
static void nested_irq0_report(void){
 log_text("NESTED.irq0 samples=");log_hex(firmware_vm.nested_current->irq0_cost.samples);
 log_text(" ticks_100ns=");log_hex(firmware_vm.nested_current->irq0_cost.elapsed);
 log_text(" at_least_4ms=");log_hex(firmware_vm.nested_current->irq0_cost.over_period);
 log_text(" l1_vmx_ops=");log_hex(firmware_vm.nested_current->irq0_cost.ops_total);log_text("\n");
}
#endif
#include "../../../hvpp/mach/umach.h"
#include "../../../hvpp/vm/guest_control.h"
#include "../../core/instance.h"
#include "../../../include/syle/host_context.h"
#ifdef SYLE_FIRMWARE_PERSISTENT
#include "../../../include/syle/host_dma.h"
#endif

#ifdef SYLE_BOOT_PERF
static bool persistent_checkpoint(void *context){(void)context;return host_log_checkpoint();}
static bool persistent_job_irq(void *context,bool level){return persistent_irq(context,level);}
static uint64_t persistent_job_clock(void *context){(void)context;return fmp_tsc();}
static void persistent_shutdown_flushed(void *context){(void)context;log_text("FMG.S5_DISK_FLUSHED\n");}
static void persistent_job(void *context){
 struct firmware_vm *vm=context;
 const struct firmware_block_work_ops ops={
  .context=vm,.checkpoint=persistent_checkpoint,.irq=persistent_job_irq,
  .clock=persistent_job_clock,.shutdown_flushed=persistent_shutdown_flushed,
 };
 firmware_block_work_run(&vm->devices->state->block_work,vm->devices->disk,&vm->devices->backing.store,&ops);
}
#include "firmware_boot_perf.inc"
#endif
static void fmg_emit(uint8_t b){
 if(!firmware_control_emit(&firmware_vm.control,b))fmg_io_failed=true;
}
static bool fmg_input(struct firmware_vm *vm){
 (void)disk_input; /* The managed profile never consumes the host serial port. */
 uint8_t b;if(!firmware_control_peek(&vm->control,&b))return true;
 if(vm->bsp.legacy_pic.active){
  if(vm->devices->state->legacy.uart.uart.rc)return true;
  bool accepted=false;if(!lpd_send(&vm->devices->state->legacy,b,&accepted)||!accepted)return false;
 }else{
  if(!vm->devices->state->console.command||vm->devices->state->console.uart.rc||(vm->devices->state->console.uart.mcr&16))return true;
  if(!fcon_receive(&vm->devices->state->console,b))return false;
 }
 firmware_control_consume(&vm->control);return true;
}
static struct host_context fmg_enter(void){
 struct host_context s={0};
 if(!host_context_enter(&s))fatal();
#ifdef SYLE_HOST_PARALLEL
 if(!FW_QUIESCENT())fatal();
#endif
 return s;
}
static void fmg_leave(struct host_context*s){if(!host_context_leave(s))fatal();}
#include "firmware_host_resources.inc"
/* Diagnostics follow the selected execution owner, including an AP or L2.
 * A retained VMXON session alone does not provide readable VMCS fields. */
static bool fmg_vmcs_selected(void){
 const struct firmware_cpu_session *session=&host_pool.bsp;
#ifdef SYLE_HOST_PARALLEL
 if(!host_pool.count||host_pool.selected>=FW_CPU_COUNT)return false;
 unsigned owner=fmp_owner(host_pool.selected);
 if(owner)session=&host_pool.aps[owner-1].session;
#endif
 return session->host.cpu.active&&session->backend.bound&&
        session->backend.active&&session->backend.current;
}
#ifdef SYLE_WINDOWS_GUEST
/* Inspect a stopped Windows queue before teardown. Read only ring metadata
 * and the request header, even when the transport has revoked its adapter. */
static void fmg_windows_queue_failure(void){
 uint64_t qualification;
 if(!firmware_vm.devices->disk->pfn)return;
 /* A secondary CPU may have submitted the failed request while the BSP
  * exited for its timer. Its VMCS does not describe the queue access. */
 if(!firmware_vm.devices->disk->failed && (!fmg_vmcs_selected()||!rd(0x6400,&qualification)||
    qualification!=(((uint64_t)firmware_vm.devices->disk->bar+16)<<16|1)))return;
 uint64_t base=(uint64_t)firmware_vm.devices->disk->pfn<<12;
 uint16_t avail,used,head;
 log_text("FMG.DISK_NOTIFY device_failed=");log_hex(firmware_vm.devices->disk->failed);
 log_text(" backend_failure_line=");log_hex(firmware_vm.devices->disk->backend.failure_line);
 log_text(" adapter_active=");log_hex(firmware_vm.devices->disk_ram.active);
 log_text(" last_index=");log_hex(firmware_vm.devices->disk->backend.index);
 if(!fwm_read_ram(firmware_vm.memory,base+2050,&avail,2)||!fwm_read_ram(firmware_vm.memory,base+4098,&used,2))return;
 log_text(" avail=");log_hex(avail);log_text(" used=");log_hex(used);log_text("\n");
 if(avail==used||!fwm_read_ram(firmware_vm.memory,base+2052+2*(used%128),&head,2))return;
 bool seen[128]={0};
 for(unsigned i=0;head<128&&!seen[head];i++){
  struct {uint64_t addr;uint32_t length;uint16_t flags,next;} desc;
  if(!fwm_read_ram(firmware_vm.memory,base+16*head,&desc,sizeof desc))return;
  seen[head]=true;
  log_text(" desc=");log_hex(head);log_text(" addr=");log_hex(desc.addr);
  log_text(" length=");log_hex(desc.length);log_text(" flags=");log_hex(desc.flags);
  if(!i&&desc.length==16&&!(desc.flags&2)){
   struct {uint32_t kind,reserved;uint64_t sector;} header;
   if(fwm_read_ram(firmware_vm.memory,desc.addr,&header,sizeof header)){
    log_text(" kind=");log_hex(header.kind);log_text(" sector=");log_hex(header.sector);
   }
  }
  log_text("\n");
  if(!(desc.flags&1))return;
  head=desc.next;
 }
}
#endif
#ifdef SYLE_KERNEL_DEBUG
static void fmg_debug_vm_field(const char *name,uint32_t encoding){
 uint64_t value;
 log_text(name);
 if(rd(encoding,&value))log_hex(value);
 else log_text("unavailable\n");
}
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
 static const char *const names[]={"rax=","rbx=","rcx=","rdx=","rsi=","rdi=","rbp=",
  "r8=","r9=","r10=","r11=","r12=","r13=","r14=","r15="};
 log_text("L1 vCPU=");log_hex(pf_stop.id);
 log_text("fault VA=");log_hex(pf_stop.address);
 log_text("PF error=");log_hex(pf_stop.error);
 fmg_debug_vm_field("L1 RIP=",0x681e);fmg_debug_vm_field("L1 RSP=",0x681c);
 fmg_debug_vm_field("L1 CR3=",0x6802);fmg_debug_vm_field("L1 RFLAGS=",0x6820);
 for(unsigned i=0;i<15;i++){log_text(names[i]);log_hex(pf_stop.cpu->gpr[i]);}
}
static bool debug_pf_exit(unsigned id,struct firmware_vcpu_execution *vcpu,uint64_t address){
 struct lvn_context *cpu=&vcpu->native;
 if(vcpu->debug_pf.busy){vcpu->debug_pf.failed=true;return false;}
 if(vcpu->debug_pf.failed||vcpu->debug_pf.pending||vcpu->gp.pending||vcpu->gp.failed||vcpu->gp.busy)return false;
 uint64_t info,error,vector,event,cs,flags;
 if(!rd(0x4404,&info)||info!=0x80000b0e||!rd(0x4406,&error)||error>UINT32_MAX||
    !rd(0x4408,&vector)||(vector&(1u<<31))||!rd(0x4016,&event)||(event&(1u<<31))||
    !rd(0x0802,&cs)||!rd(0x6820,&flags))return false;
 if(host_debug_pf_armed() && !address && !(cs&3) && !(error&0x16)){
  host_debug_pf_hit();
  pf_stop=(__typeof__(pf_stop)){id,address,error,cpu};
  host_debug_stop("L1 kernel read page fault",fmg_debug_pf_snapshot,fmg_debug_read_entry);
  pf_stop.cpu=0;
 }
 if(!vcpu_debug_pf_stage(&vcpu->debug_pf,flags,(uint32_t)error,0,pic_write))return false;
 cpu->cr2=address;
 return true;
}
#endif
static unsigned fmg_debug_failure_line;
static void fmg_debug_failed_step(void){
 log_text("source line=");log_hex(fmg_debug_failure_line);
 log_text("managed exit reason=");log_hex(fmg_reason);
 if(fmg_vmcs_selected()){
  fmg_debug_vm_field("guest RIP=",0x681e);
  fmg_debug_vm_field("guest CR3=",0x6802);
  fmg_debug_vm_field("exit qualification=",0x6400);
 }
}
#ifdef SYLE_KERNEL_DEBUG_NESTED
static void fmg_debug_trace_cr0(struct nested_l1_context *ctx,bool entering){
 log_text(entering?"KDB.CR0 ENTER cpu=":"KDB.CR0 EXIT cpu=");log_hex(ctx-firmware_vm.nested);
 log_text("previous_or_current_reason=");log_hex(ctx->debug_cr0_exit-1);
 fmg_debug_vm_field("rip=",0x681e);
 fmg_debug_vm_field("rsp=",0x681c);
 fmg_debug_vm_field("cs=",0x0802);
 fmg_debug_vm_field("cr0=",0x6800);
 fmg_debug_vm_field("cr0_mask=",0x6000);
 fmg_debug_vm_field("cr0_shadow=",0x6004);
 fmg_debug_vm_field(entering?"entry_event=":"exit_interruption=",entering?0x4016:0x4404);
 if(!entering){log_text("qualification=");log_hex(ctx->entry.qualification);}
 log_text("rax=");log_hex(ctx->l1_native->gpr[0]);
 log_text("rcx=");log_hex(ctx->l1_native->gpr[2]);
 log_text("rdx=");log_hex(ctx->l1_native->gpr[3]);
}
static void fmg_debug_nested_exit(void){
 const struct nested_l1_context *ctx=firmware_vm.nested_current;
 log_text("L1 vCPU=");log_hex(ctx-firmware_vm.nested);
 log_text("L2 exit reason=");log_hex(ctx->entry.reason);
 log_text("L2 exit qualification=");log_hex(ctx->entry.qualification);
 fmg_debug_vm_field("L2 RIP=",0x681e);
 if(ctx->entry.reason==48)fmg_debug_vm_field("L2 guest physical address=",0x2400);
 if(ctx->entry.reason==31||ctx->entry.reason==32){
  log_text("L2 MSR=");log_hex((uint32_t)ctx->l1_native->gpr[2]);
  fmg_debug_vm_field("L2 CS=",0x0802);
 }
 if(ctx->entry.reason==0)fmg_debug_vm_field("L2 exit interruption=",0x4404);
}
#endif
#endif
static void fmg_dump_failure_log(void){
 if(host_log_failure_checkpoint())return;
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 extern void firmware_save_crash_log(void);
 firmware_save_crash_log();
#endif
}
static int fmg_failed_step(struct firmware_vm *vm,unsigned line){
 extern void log_output_mode(unsigned);
 log_output_mode(0);
 vm->control.failed=true;console_sample_quiet=false;
#ifdef SYLE_NESTED_VMX
 for(unsigned i=0;vm->nested_enabled&&i<FW_CPU_COUNT;i++){
  const struct nested_l1_context *ctx=&vm->nested[i];
  /* Reflection can consume the prepared entry before host-state checks fail. */
  if(!ctx->vmcs.prepared&&!(ctx==vm->nested_current&&ctx->entry.stage&&
     (fmg_reason==20||fmg_reason==24)))continue;
  log_text("NESTED.l1_cpu=");log_hex(i);
  log_text("NESTED.walk=");log_hex(ctx->entry.walk_status);log_text(" fill=");log_hex(ctx->entry.fill_status);
  log_text(" attempt=");log_hex(ctx->entry.attempt);log_text(" vectoring=");log_hex(ctx->entry.vectoring);
  log_text(" exit_rip=");log_hex(ctx->entry.exit_rip);
  log_text("NESTED.stage=");log_hex(ctx->entry.stage);log_text(" field=");log_hex(ctx->entry.field);
  log_text(" en=");log_hex(ctx->entry.en);log_text(" sec=");log_hex(ctx->entry.sec);
  log_text(" event=");log_hex(ctx->entry.event);log_text(" rip=");log_hex(ctx->entry.rip);log_text(" link=");log_hex(ctx->entry.link);
  log_text("NESTED.entry eptp12=");log_hex(ctx->entry.eptp12);
  log_text(" entry_loads=");log_hex(ctx->entry.entry_count);log_text(" exit_loads=");log_hex(ctx->entry.exit_count);
  log_text(" exit_stores=");log_hex(ctx->entry.store_count);log_text(" cr0=");log_hex(ctx->entry.guest_cr0);
  log_text(" cr3=");log_hex(ctx->entry.guest_cr3);log_text(" cr4=");log_hex(ctx->entry.guest_cr4);
  log_text(" entered=");log_hex(ctx->entry.entered);log_text(" exit02=");log_hex(ctx->entry.reason);
  log_text(" qualification=");log_hex(ctx->entry.qualification);log_text(" l2_gpa=");log_hex(ctx->entry.gpa);
  log_text(" instruction_error=");log_hex(ctx->entry.vm_instruction_error);log_text("\n");
 }
 if(vm->nested_enabled){log_text("NESTED.last_field=");log_hex(vm->nested_current->last_field);log_text("\n");}
#endif
#ifdef SYLE_GUEST_SMP
 log_text("FMG.LAPIC svr_writes=");log_hex(firmware_vm.smp.svr_changes);log_text(" svr=");log_hex(vm->bsp.lapic.irq.svr);log_text(" pic=");log_hex(vm->bsp.legacy_pic.active);log_text("\n");
#ifdef SYLE_WINDOWS_GUEST
 if(firmware_ap.last_reason==31||firmware_ap.last_reason==32){
  log_text("FMG.AP_MSR cpu=");log_hex(firmware_vm.selected_ap);
  log_text(" msr=");log_hex((uint32_t)firmware_ap.execution.native.gpr[2]);log_text("\n");
 }
#endif
 log_text("FMG.AP id=");log_hex(firmware_vm.selected_ap);log_text(" entries=");log_hex(firmware_ap.entries);log_text(" init_count=");log_hex(firmware_ap.starts);log_text(" reason=");log_hex(firmware_ap.last_reason);log_text(" rip=");log_hex(firmware_ap.last_rip);log_text(" qual=");log_hex(firmware_ap.last_qual);log_text(" cr0=");log_hex(firmware_ap.execution.mode.cr0);log_text(" cr4=");log_hex(firmware_ap.execution.mode.cr4);log_text(" efer=");log_hex(firmware_ap.execution.mode.efer);log_text(" operand=");log_hex(firmware_ap.last_operand);log_text(" mmio_value=");log_hex(firmware_ap.mmio_value);log_text(" icr=");log_hex(firmware_vm.smp.icr_low);log_text("\n");
#endif
#ifdef SYLE_WINDOWS_GUEST
 if(firmware_vm.devices->disk->failed||fmg_reason==30)fmg_windows_queue_failure();
 log_text("FMG.WINDOWS irq_handoff=");log_hex(firmware_vm.interrupts.active);
 if(fmg_reason==10||fmg_reason==16||fmg_reason==30||fmg_reason==52){
  uint64_t field;
  if(rd(0x0802,&field)){log_text(" cs=");log_hex(field);}
  if(rd(0x4816,&field)){log_text(" cs_ar=");log_hex(field);}
  if(rd(0x0804,&field)){log_text(" ss=");log_hex(field);}
  if(rd(0x4818,&field)){log_text(" ss_ar=");log_hex(field);}
  if(rd(0x4824,&field)){log_text(" interruptibility=");log_hex(field);}
  if(rd(0x6822,&field)){log_text(" pending_debug=");log_hex(field);}
  if(rd(0x681a,&field)){log_text(" dr7=");log_hex(field);}
  if(rd(0x4016,&field)){log_text(" entry_event=");log_hex(field);}
 }
 log_text(" disk_bar=");log_hex(firmware_vm.devices->disk->bar);
 log_text(" disk_command=");log_hex(firmware_vm.devices->disk->command);
 log_text(" disk_status=");log_hex(firmware_vm.devices->disk->status);
 log_text(" disk_pfn=");log_hex(firmware_vm.devices->disk->pfn);
 log_text(" cmos_index=");log_hex(vm->devices->state->rtc.rtc.index);
 log_text(" ioapic_selector=");log_hex(firmware_vm.devices->state->ioapic.io.selector);
 log_text(" firmware_timer_masked=");log_hex(vm->bsp.irq_session.owner.masked);
 log_text(" firmware_timer_pending=");log_hex(vm->bsp.irq_session.owner.pending);
 log_text(" firmware_timer_isr=");log_hex(vm->bsp.irq_session.owner.in_service);
 log_text(" irq_staged=");log_hex(firmware_vm.interrupts.staged);log_text(" irq_accepted=");log_hex(firmware_vm.interrupts.accepted);
 log_text(" lapic_eois=");log_hex(firmware_vm.interrupts.eois);
 log_text(" hpet_irq_enabled=");log_hex(vm->devices->state->hpet.irq.enabled);
 log_text(" rax=");log_hex(vm->bsp.native.gpr[0]);log_text(" rdx=");log_hex(vm->bsp.native.gpr[3]);log_text("\n");
#endif
 log_text("FMG.STEP_FAILED generation=");log_hex(vm->control.generation);log_text(" line=");log_hex(line);
 log_text(" exits=");log_hex(fmg_observed);log_text(" reason=");log_hex(fmg_reason);
 if(fmg_reason==31||fmg_reason==32){log_text(" guest_msr=");log_hex((uint32_t)vm->bsp.native.gpr[2]);
  if(fmg_reason==32){log_text(" guest_value=");log_hex(((uint64_t)(uint32_t)vm->bsp.native.gpr[3]<<32)|(uint32_t)vm->bsp.native.gpr[0]);}}
 if(fmg_vmcs_selected()){uint64_t v=0;rd(0x681e,&v);log_text(" rip=");log_hex(v);rd(0x6400,&v);log_text(" qual=");log_hex(v);if(fmg_reason==48&&rd(0x2400,&v)){log_text(" gpa=");log_hex(v);
#ifdef SYLE_GUEST_SMP
 log_text(" rsi=");log_hex(vm->bsp.native.gpr[4]);
#endif
}}
#ifdef SYLE_WINDOWS_GUEST
 if(fmg_vmcs_selected()){
  uint64_t rip,qual,value;
  if(rd(0x681e,&rip)){
   uint8_t bytes[15];size_t count=io_instruction_fetch(rip,bytes);
   log_text(" instruction_bytes=");log_hex(count);
   for(size_t i=0;i<count&&i<6;i++){log_text(" byte=");log_hex(bytes[i]);}
  }
  if(fmg_reason==28&&rd(0x6400,&qual)&&vcpu_reg_read(firmware_vm.bsp.native.gpr,(qual>>8)&15,&value)){
   log_text(" cr_operand=");log_hex(value);
   if((qual&15)==4){
    log_text(" guest_cr4=");log_hex(firmware_vm.bsp.mode.cr4);
    if(rd(0x6002,&value)){log_text(" cr4_mask=");log_hex(value);}
    if(rd(0x6006,&value)){log_text(" cr4_shadow=");log_hex(value);}
   }
  }
  if(fmg_reason==0&&rd(0x4404,&value)){log_text(" interruption=");log_hex(value);}
  if(rd(0x6800,&value)){log_text(" cr0=");log_hex(value);}
  if(rd(0x6804,&value)){log_text(" cr4=");log_hex(value);}
  if(rd(0x6820,&value)){log_text(" rflags=");log_hex(value);}
 }
#endif
 log_text("\n");
#ifdef SYLE_BOOT_PERF
 if(firmware_vm.devices->disk->failed){
  log_text("FMG.DISK_FAILED stage=");log_text(vm->devices->state->block_work.failure?vm->devices->state->block_work.failure:"transport");
  log_text(" backend_line=");log_hex(firmware_vm.devices->disk->backend.failure_line);
  log_text(" index=");log_hex(firmware_vm.devices->disk->backend.index);
  host_block_report_failure(&firmware_vm.devices->backing);
  log_text("\n");
 }
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
 #ifdef SYLE_GUEST_SMP
 /* Keep the failing AP context at the tail, after the BSP dump, so both
  * the screen and the bounded EFI fallback retain the actual failure. */
 if(firmware_ap.failure_step){
  log_text("FMG.AP_FAILURE_TAIL step=");log_text(firmware_ap.failure_step);
  log_text(" cpu=");log_hex(firmware_vm.selected_ap);
  log_text(" current_exit=");log_hex(firmware_ap.failure_current_exit);
  log_text(" reason=");log_hex(firmware_ap.last_reason);
  log_text(" rip=");log_hex(firmware_ap.last_rip);
  log_text(" qual=");log_hex(firmware_ap.last_qual);
  log_text(" rax=");log_hex(firmware_ap.execution.native.gpr[0]);
  log_text(" rcx=");log_hex(firmware_ap.execution.native.gpr[2]);
  log_text(" rdx=");log_hex(firmware_ap.execution.native.gpr[3]);log_text("\n");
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
static uint64_t fmg_hash(uint64_t h,const void*p,size_t n){const uint8_t*b=p;for(size_t i=0;i<n;i++){h^=b[i];h*=UINT64_C(1099511628211);}return h;}
/* A diagnostic integrity digest, not a cryptographic security claim. Includes
 * all owned guest RAM, exact current VMCS fields, GPRs and saved guest FX/MSRs.
 * No sampling, dispatch, clock advancement or event mutation occurs here. */
static bool fmg_snapshot(struct firmware_vm *vm,uint64_t*out){
 if(!out||!host_pool.bsp.host.ready||!host_pool.bsp.host.cpu.active||!vm->memory->prepared||!safe()||lvn_armed_rip||
 (vm->bsp.legacy_pic.active&&vm->bsp.legacy_pic.runtime.inflight)||vm->bsp.irq_session.active_attempt)return false;
 uint64_t current=UINT64_MAX;unsigned char bad;
 __asm__ volatile("vmptrst %1;setna %0":"=qm"(bad),"=m"(current)::"cc","memory");
 if(bad||current!=host_pool.bsp.host.vmcs.page)return false;
 uint64_t h=UINT64_C(1469598103934665603);
 h=fmg_hash(h,&current,sizeof current);h=fmg_hash(h,&vm->memory->eptp,sizeof vm->memory->eptp);
 const uint32_t fields[]={0x681e,0x681c,0x6820,0x6800,0x6802,0x6804,0x2806,0x680e,0x6810,0x0802,0x0804,0x4816,0x4818,0x4016,0x4018,0x401a,0x4824,0x4826,0x4002,0x401e,0x201a};
 for(unsigned i=0;i<sizeof fields/sizeof*fields;i++){uint64_t v;if(!rd(fields[i],&v))return false;h=fmg_hash(h,&v,sizeof v);}
 h=fmg_hash(h,vm->bsp.native.gpr,sizeof vm->bsp.native.gpr);h=fmg_hash(h,&vm->bsp.native.resume,sizeof vm->bsp.native.resume);h=fmg_hash(h,&vm->bsp.state.guest,sizeof vm->bsp.state.guest);
 for(unsigned p=0;p<FWM_RAM_PAGES;p++){
  if(!fwm_owned_page(vm->memory,vm->memory->ram[p]))return false;
  const void*v=vm->memory->owner.map(vm->memory->owner.context,vm->memory->ram[p]);if(!v)return false;
  h=fmg_hash(h,v,4096);
 }
 for(unsigned p=0;p<vm->memory->flash_pages;p++){
  if(!fwm_owned_page(vm->memory,vm->memory->flash[p]))return false;
  const void*v=vm->memory->owner.map(vm->memory->owner.context,vm->memory->flash[p]);if(!v)return false;h=fmg_hash(h,v,4096);
 }
 for(unsigned p=0;p<FWM_TABLE_PAGES;p++)if(vm->memory->tables[p]){
  if(!fwm_owned_page(vm->memory,vm->memory->tables[p]))return false;
  const void*v=vm->memory->owner.map(vm->memory->owner.context,vm->memory->tables[p]);if(!v)return false;h=fmg_hash(h,v,4096);
 }
#define HASH(x) h=fmg_hash(h,&x,sizeof x)
#ifdef SYLE_WINDOWS_GUEST
 uint64_t pat;if(!rd(0x2804,&pat))return false;
 HASH(vm->bsp.native_paging);HASH(vm->bsp.tpr);HASH(vm->devices->state->ioapic);HASH(vm->devices->state->ps2);HASH(pat);HASH(vm->memory->win_msrs);HASH(vm->interrupts);HASH(vm->bsp.native.guest_dr6);
#endif
#ifdef SYLE_NESTED_VMX
 HASH(vm->nested_enabled);
 if(vm->nested_enabled)for(unsigned i=0;i<FW_CPU_COUNT;i++){
  HASH(vm->nested[i].vmcs);HASH(vm->nested[i].parked_vmcs);HASH(vm->nested[i].entry);HASH(vm->nested[i].cache);
#if NESTED_L1_CPUS > 2
  HASH(vm->nested[i].pause_backoff);
#endif
 }
#endif
#ifdef SYLE_GUEST_SMP
 HASH(vm->smp);HASH(vm->aps);
#ifdef SYLE_RUNTIME_SMP
 HASH(vm->bsp_halted);
#endif
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  vm->selected_ap=id;
  bool ap_ok=(vm->aps[vm->selected_ap-1]).page&&FW_SWITCH(host_pool.bsp.host.vmcs.page,(vm->aps[vm->selected_ap-1]).page);
  if(ap_ok){
   for(unsigned i=0;i<host_pool.bsp.host.plan.count;i++){
    uint64_t value;
    if(!rd(host_pool.bsp.host.plan.fields[i].encoding,&value)){ap_ok=false;break;}
    h=fmg_hash(h,&value,sizeof value);
   }
   if(!FW_SWITCH((vm->aps[vm->selected_ap-1]).page,host_pool.bsp.host.vmcs.page))fatal();
  }
  vm->selected_ap=1;
  if(!ap_ok)return false;
 }
#endif
#if defined(SYLE_GUEST_SMP) || defined(SYLE_WINDOWS_GUEST)
 HASH(vm->devices->state->hpet);HASH(vm->devices->state->hpet_delivery);HASH(vm->devices->state->hpet_access);
#endif
 HASH(vm->rom);HASH(vm->bsp.apic_accessed);HASH(vm->bsp.apic_svr_dirty);HASH(vm->bsp.tpm_absent);HASH(vm->bsp.cache);HASH(vm->bsp.cache_attempted);
 HASH(vm->devices->state->disk_access);HASH(vm->devices->state->block_work);HASH(vm->platform_control);HASH(vm->devices->state->console);HASH(vm->devices->state->post);HASH(vm->bsp.microcode);
 HASH(vm->paging_policy);HASH(vm->startup_paging_policy);
 HASH(vm->bsp.mode);HASH(vm->bsp.lapic);HASH(vm->bsp.event_commit);HASH(vm->bsp.irq_session);HASH(vm->bsp.irq_window);HASH(vm->bsp.halt);HASH(vm->bsp.pause);HASH(vm->bsp.firmware_apic);HASH(vm->tsc);HASH(vm->devices->state->pci);HASH(vm->devices->state->rtc);HASH(vm->devices->state->firmware_config);HASH(vm->bsp.debug_read);HASH(*firmware_vm.devices->disk);HASH(vm->devices->state->legacy);HASH(vm->devices->state->legacy_ready);HASH(vm->bsp.legacy_pic);HASH(vm->bsp.gp);HASH(vm->bsp.gp_history);HASH(vm->bsp.debug_pf);HASH(vm->devices->state->pit2);HASH(vm->devices->state->pit2_ready);HASH(vm->bsp.debug);
#undef HASH
 *out=h;return true;
}
/* Legal only after all VMCS/EPT users detach, store close and complete RAM
 * release (or the explicit warm-reset path). Instance VMXON remains live.
 * This is fresh-domain initialization, never a reset of live IRQ/VMCS owners. */
static void fmg_fresh_domain(struct firmware_vm *vm){
#define ZERO(x) x=(__typeof__(x)){0}
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_FIRMWARE_PERSISTENT)
 ZERO(pci_pt_failure);
#endif
#if defined(SYLE_GUEST_SMP) || defined(SYLE_WINDOWS_GUEST)
 ZERO(vm->devices->state->hpet_delivery);
 ZERO(vm->devices->state->hpet_access);
 hpet_init(&vm->devices->state->hpet,
#ifdef SYLE_WINDOWS_GUEST
 true
#else
 false
#endif
 );
#ifdef SYLE_WINDOWS_GUEST
#ifdef SYLE_WINDOWS_EXIT_PROFILE
#ifdef SYLE_HOST_PARALLEL
#ifdef SYLE_TRACE_WINDOWS_IPI
 ZERO(win_ipi_profile);win_post_receipt_group=false;
 for(unsigned id=0;id<FW_CPU_CAPACITY;id++)
  for(unsigned v=0;v<256;v++)win_pending_ipi[id][v]=0;
#endif
 win_bitmap_ready=false;win_slice=0;
 for(unsigned i=0;i<FW_CPU_CAPACITY;i++)ZERO(win_round[i]);
 for(unsigned i=0;i<=FMP_RUN;i++)ZERO(win_wait[i]);
#endif
 ZERO(win_bsp_tsc);ZERO(win_exit_profile[0]);ZERO(win_exit_profile[1]);
#endif
 win_ps2_reset();win_irq_reset();win_user_cpuid_seen=win_user_pause_seen=win_step_read_seen=false;
#endif
#endif
#ifdef SYLE_TRACE_L1_LATENCY
 for(unsigned id=0;id<FW_CPU_COUNT;id++)ZERO(l1_latency[id]);
#endif
#ifdef SYLE_NESTED_VMX
 ZERO(vm->nested_current->irq0_cost);
#endif
#ifdef SYLE_TRACE_L2_CLOCK
 nested_clock_count=0;
 ZERO(nested_timer_counters[0]);ZERO(nested_timer_counters[1]);
#endif
 ZERO(vm->bsp.debug_read);ZERO(vm->bsp.irq_session);ZERO(vm->bsp.irq_route);ZERO(vm->bsp.irq_window);ZERO(vm->bsp.pause);ZERO(vm->bsp.halt);halt_supported=false;vm->bsp.halt_eois=vm->bsp.halt_last_eoi_wake=0;
 vm->trace_quiet=false;
 ZERO(vm->rom);
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(!win_warm_restart)
#endif
 {ZERO(*vm->memory);}
 ZERO(vm->bsp);ZERO(cpu);ZERO(vm->devices->state->pci);ZERO(vm->devices->state->rtc);ZERO(vm->devices->state->rtc_access);ZERO(vm->devices->state->firmware_config);ZERO(vm->devices->state->pic);ZERO(vm->bsp.firmware_apic);ZERO(clock_source);ZERO(vm->tsc);
 ZERO(observation_trace);observation_deferred=observation_finished=console_sample_quiet=false;
#if defined(SYLE_FIRMWARE_CONSOLE_PROBE) || defined(SYLE_FIRMWARE_DISK_PROBE)
 console_count=0;
#endif
 ZERO(vm->devices->state->console);ZERO(*firmware_vm.devices->disk);ZERO(firmware_vm.devices->disk_ram);ZERO(vm->bsp.microcode);ZERO(vm->devices->state->pit2);vm->devices->state->pit2_ready=false;ZERO(vm->bsp.debug);ZERO(vm->devices->state->legacy);ZERO(vm->bsp.legacy_pic.runtime);vm->devices->state->legacy_ready=vm->bsp.legacy_pic.active=vm->bsp.legacy_pic.window=false;vm->bsp.legacy_pic.irq5_receipts=0;
 ZERO(vm->devices->state->post);ZERO(vm->bsp.gp);ZERO(vm->bsp.gp_history);
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(!win_warm_restart)
#endif
 {ZERO(firmware_vm.devices->backing.store);}
 ZERO(vm->platform_control);ZERO(vm->devices->state->block_work);ZERO(vm->devices->state->disk_access);
 fmg_observed=fmg_reason=0;fmg_io_failed=false;
 firmware_control_reset_io(&vm->control);
#undef ZERO
}
/* These checks consume the existing native teardown state. The C++ owner
 * never interprets a destructor, a timeout or a software pause as proof that
 * VMCS/EPT/DMA users detached. Caller holds fmg_enter's stopped-owner cut. */
/* Executed on the controller with interrupts/entry submission excluded.
 * A selected AP may have exited; selection alone does not mean it is running. */
static bool fmg_memory_quiescent(void *context,const struct firmware_memory *memory){
 struct firmware_vm *vm=context;
 if(vm!=&firmware_vm||memory!=vm->memory||lvn_armed_rip||vm->bsp.state.host_dirty)return false;
#ifdef SYLE_HOST_PARALLEL
 if(host_pool.bsp_id!=fmp_lapic_id())return false;
 for(unsigned i=0;i<FMP_HOST_CPUS-1;i++)
  if(!fmp_idle(&host_pool.aps[i])||fmp_faulted(&host_pool.aps[i]))return false;
#else
 if(!FW_QUIESCENT())return false;
#endif
#ifdef SYLE_GUEST_SMP
 for(unsigned id=1;id<FW_CPU_COUNT;id++)if(vm->aps[id-1].execution.state.host_dirty)return false;
#endif
 return true;
}
static bool fmg_memory_invalidate(void *context,const struct firmware_memory *memory,uint64_t root){
 if(!fmg_memory_quiescent(context,memory)||root!=memory->eptp)return false;
#ifdef SYLE_HOST_PARALLEL
 return fmp_shared_invept();
#else
 return !host_pool.bsp.host.cpu.active||host_pool.bsp.ops.invept(host_pool.bsp.ops.context,root);
#endif
}
static bool fmg_memory_detached(void *context,const struct firmware_memory *memory){
 struct firmware_vm *vm=context;
 if(vm!=&firmware_vm||memory!=vm->memory||vm->bsp.state.host_dirty||
    vm->devices->disk_ram.active||vm->devices->backing.pending||
    vm->devices->backing.servicing||(vm->devices->state&&vm->devices->state->block_work.active)||
    host_pool.bsp.host.quarantined||host_pool.bsp.host.ready||host_pool.bsp.host.vmcs.page)return false;
 if(host_pool.bsp.host.cpu.active&&host_pool.bsp.host.vmcs.eptp&&!host_pool.bsp.host.vmcs.detached)return false;
#ifdef SYLE_HOST_PARALLEL
 if(!FW_QUIESCENT())return false;
 for(unsigned id=1;id<FMP_HOST_CPUS;id++){
  const struct lvh_context *host=&host_pool.aps[id-1].session.host;
  if(host->quarantined||host->ready||host->vmcs.page||
     (host->cpu.active&&host->vmcs.eptp&&!host->vmcs.detached))return false;
 }
#endif
#ifdef SYLE_GUEST_SMP
 for(unsigned id=1;id<FW_CPU_COUNT;id++)if(vm->aps[id-1].page||vm->aps[id-1].execution.state.host_dirty)return false;
#endif
#ifdef SYLE_NESTED_VMX
 if(vm->nested_enabled)for(unsigned id=0;id<FW_CPU_COUNT;id++){
  const struct nested_l1_context *nested=&vm->nested[id];
  if(nested->cpu.page||nested->composed.root||nested->composed_budget.pages)return false;
#ifdef SYLE_WINDOWS_GUEST
  if(nested->win_ept.root_hpa||nested->win_ept.pages)return false;
#endif
 }
#endif
 return true;
}
static bool fmg_memory_can_release(void *context,const struct firmware_memory *memory){
 struct firmware_vm *vm=context;
 if(!fmg_memory_detached(context,memory))return false;
 if(vm->devices->backing.store.sectors)return false;
#ifdef SYLE_FIRMWARE_PERSISTENT
 if(pci_pt_active()||host_dma_active())return false;
#endif
 return true;
}
static bool fmg_memory_can_retain(void *context,const struct firmware_memory *memory){
 if(!fmg_memory_detached(context,memory))return false;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
#ifdef SYLE_FIRMWARE_PERSISTENT
 /* The warm profile retains the IOMMU domain. Recheck real device quiescence
  * before clearing RAM; an active mapping alone is never a stop receipt. */
 if(!pci_pt_quiesce_restart())return false;
#endif
 return true;
#else
 return false;
#endif
}
static bool fmg_clock_sample_ns(void *ctx,uint64_t *out){
 struct lhcr_source *src=ctx;
 struct lhc_sample sample;
 if(!src||!out||!src->sample||!src->properties.verified||!src->properties.invariant||
    src->properties.hz<1000000||src->properties.hz>UINT64_C(10000000000)||
    !src->sample(src->ctx,&sample)||sample.epoch!=src->properties.epoch||
    sample.cpu!=src->properties.cpu)return false;
 const uint64_t seconds=sample.tsc/src->properties.hz;
 const uint64_t fraction=(sample.tsc%src->properties.hz)*UINT64_C(1000000000)/src->properties.hz;
 if(seconds>(UINT64_MAX-fraction)/UINT64_C(1000000000))return false;
 *out=seconds*UINT64_C(1000000000)+fraction;
 return true;
}
static int fmg_prepare(void*ctx,uint64_t profile){
 if(ctx!=&firmware_vm)return 1;
 struct firmware_vm *vm=ctx;
 struct host_context saved=fmg_enter();int result=1;
 if(vm->control.owned||vm->control.generation==UINT64_MAX||
    vm->devices->backing.pending||vm->devices->backing.servicing||(vm->devices->state&&vm->devices->state->block_work.active))goto done;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
 vm->vcpu_count=host_pool.count;
#endif
#ifdef SYLE_RUNTIME_SMP
 uint64_t requested=profile>>SYLE_GUEST_CREATE_VCPU_SHIFT;
 profile&=SYLE_GUEST_CREATE_PROFILE_MASK;
 if(!requested)requested=SYLE_GUEST_VCPU_COUNT;
 if(requested>FW_CPU_CAPACITY)goto done;
#ifdef SYLE_NESTED_VMX
 if(profile==SYLE_GUEST_NESTED_BOOT_PROFILE&&requested>NESTED_L1_CPUS)goto done;
#endif
#endif
#ifdef SYLE_NESTED_VMX
 if(profile!=SYLE_GUEST_BOOT_PROFILE&&profile!=SYLE_GUEST_NESTED_BOOT_PROFILE)goto done;
 vm->nested_enabled=profile==SYLE_GUEST_NESTED_BOOT_PROFILE;
#else
 if(profile!=SYLE_GUEST_BOOT_PROFILE)goto done;
#endif
#ifdef SYLE_RUNTIME_SMP
 vm->vcpu_count=(unsigned)requested;
 vm->bsp_halted=vm->reported_halt=false;
#endif
 if(!host_pool.resources_ready)goto done;
 const struct fwm_cpp_lifecycle_ops memory_lifecycle={vm,fmg_memory_can_release,fmg_memory_can_retain,fmg_memory_quiescent,fmg_memory_invalidate};
 bool retain_memory=false;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
 retain_memory=win_warm_restart;
#endif
 if(!fwm_cpp_bind(vm->memory,&memory_lifecycle)||!fwm_cpp_can_reset(vm->memory,retain_memory))goto done;
 firmware_vm_bind_devices(vm,syle_vm_create_devices());
 if(!vm->devices->state)goto done;
 fmg_fresh_domain(vm);
#ifdef SYLE_FIRMWARE_GRAPHICS
 firmware_display_reset();
#endif
 vm->control.owned=true;vm->control.failed=false;vm->control.paused=false;vm->control.running=false;
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(!win_warm_restart)
#endif
 vm->control.baseline_pages=pmm_get_stats().allocated_pages;
 vm->control.generation++;
#ifdef SYLE_BOOT_PERF
 perf_begin();
#endif
 if(!fmg_prepare_runtime(vm)){
  vm->control.failed=true;log_text("FMG.CREATE_FAILED stage=");log_hex(host_pool.bsp.host.open_stage);log_text("\n");
  fmg_dump_failure_log();goto done;
 }
#ifdef SYLE_GUEST_SMP
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  log_text("FMG.AP parked vmcs=");log_hex(vm->aps[id-1].page);
  log_text(" ept=");log_hex(vm->memory->eptp);log_text(" cpu=");log_hex(id);log_text("\n");
 }
#endif
 {
  if(clock_source.sample&&!syle_vm_bind_clock(&clock_source,fmg_clock_sample_ns)){
   vm->control.failed=true;goto done;
  }
  vm->vm_handle=syle_vm_active_handle();
  if(!fmg_bind_dispatch(vm)){vm->control.failed=true;goto done;}
 }
 vm->control.prepared=true;result=0;
 log_text("FMG.CREATE generation=");log_hex(vm->control.generation);log_text(" vmcs=");log_hex(host_pool.bsp.host.vmcs.page);log_text(" ept=");log_hex(vm->memory->eptp);log_text(" allocated_delta=");log_hex(pmm_get_stats().allocated_pages-vm->control.baseline_pages);log_text("\n");
 host_log_checkpoint();
 done:fmg_leave(&saved);return result;
}
static int fmg_release(void *ctx);
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
static bool menu_mouse_down;
int firmware_power_menu_key(void){
 uint8_t status=win_ps2_in(0x64);
 if(status!=0xff&&(status&1)){
  uint8_t code=win_ps2_in(0x60);
  if(!(status&0xe0)&&(code==0x1c||code==0x02))return '1';
 }
 if(!host_pointer_present())return -1;
 /* Host pointer polling requires the kernel address space. */
 struct host_context saved=fmg_enter();
 struct host_pointer_sample report;
 bool received=host_pointer_read(&report);
 fmg_leave(&saved);
 if(received){
  bool down=(report.buttons&1)!=0,pressed=down&&!menu_mouse_down;
  menu_mouse_down=down;
  if(pressed)return '1';
 }
 return -1;
}
#endif
static bool fmg_uefi_run_round(void *ctx,int *out_status){
 struct firmware_vm *vm=(struct firmware_vm *)ctx;
 struct vm_run_result result;
 if(!syle_vm_run(vm,&result)){*out_status=SYLE_UEFI_STEP_FAULTED;return false;}
 *out_status=SYLE_UEFI_STEP_CONTINUE;
 return true;
}
static int fmg_run_vm(struct firmware_vm *vm,bool resuming){
 if(!resuming&&!vm->control.running){
  if(!syle_uefi_machine_configure(vm,fmg_uefi_run_round,NULL,NULL,NULL)||!syle_uefi_machine_start())
   return fmg_failed_step(vm,__LINE__);
 }
 const int st=syle_uefi_machine_step(0);
 return st==SYLE_UEFI_STEP_CONTINUE?0:fmg_failed_step(vm,__LINE__);
}
static int fmg_start(void*ctx){
 if(ctx!=&firmware_vm)return 1;
 struct firmware_vm *vm=ctx;
 struct host_context saved=fmg_enter();int result=1;
 if(!vm->control.prepared||vm->control.failed||!safe())goto done;
 if(!fwm_cpp_synchronize(vm->memory)||!fwm_cpp_can_enter(vm->memory))goto done;
 bool resuming=vm->control.paused;
 uint64_t resume_hash=0;
 if(resuming){
  if(fmg_observed!=vm->control.entries_at_stop||!fmg_snapshot(vm,&resume_hash)||resume_hash!=vm->control.stop_hash||!syle_uefi_machine_start()){fmg_failed_step(vm,__LINE__);goto done;}
 }
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 /* Only an explicit START can enter here again after S5. */
#ifdef SYLE_BOOT_PERF
 static bool closing_s5,logging_poweroff,resume_pending_s5;
 static uint64_t s5_gen,resume_pending_hash;
 if(s5_gen!=vm->control.generation){closing_s5=false;logging_poweroff=false;resume_pending_s5=false;s5_gen=vm->control.generation;}
 bool power_on=vm->devices->state->pci.pm.poweroff&&!closing_s5;
#else
 bool power_on=vm->devices->state->pci.pm.poweroff;
#endif
 result=vm->devices->state->pci.pm.poweroff?0:fmg_run_vm(vm,resuming);
 if(!result&&!power_on&&vm->devices->state->pci.pm.poweroff){
#ifdef SYLE_BOOT_PERF
  if(firmware_vm.devices->backing.usb){
   if(!closing_s5){
    log_text("FMG.S5_RECEIVED generation=");log_hex(vm->control.generation);
    closing_s5=true;
    vm->devices->state->block_work.checkpoint_pending=true;
    vm->devices->state->block_work.shutdown_barrier=true;
   }
   if(!persistent_service(vm)){resume_pending_s5=false;result=fmg_failed_step(vm,__LINE__);goto done;}
   if(persistent_busy(vm)){
    if(resuming){resume_pending_s5=true;resume_pending_hash=resume_hash;vm->control.paused=false;}
    vm->control.running=true;goto done;
   }
  }else
#endif
  {
   log_text("FMG.S5_RECEIVED generation=");log_hex(vm->control.generation);
   if(!firmware_vm.devices->backing.store.flush(firmware_vm.devices->backing.store.ctx)){result=fmg_failed_step(vm,__LINE__);goto done;}
   log_text("FMG.S5_DISK_FLUSHED\n");
  }
#ifdef SYLE_BOOT_PERF
  if(!logging_poweroff)
#endif
  {
   if(!pci_pt_quiesce_restart()){
#ifdef SYLE_BOOT_PERF
    resume_pending_s5=false;
#endif
    result=fmg_failed_step(vm,__LINE__);goto done;}
   firmware_display_revoke();
   extern void log_output_mode(unsigned);
   log_output_mode(0);
#ifdef SYLE_BOOT_PERF
   perf_usb_commands();
#endif
   log_text("FMG.POWER_OFF generation=");log_hex(vm->control.generation);log_text("\n");
#ifdef SYLE_BOOT_PERF
   if(firmware_vm.devices->backing.usb){
    if(resuming){resume_pending_s5=true;resume_pending_hash=resume_hash;vm->control.paused=false;}
    vm->devices->state->block_work.checkpoint_pending=true;logging_poweroff=true;vm->control.running=true;goto done;
   }
#endif
  }
#ifdef SYLE_BOOT_PERF
  closing_s5=false;logging_poweroff=false;
#endif
  vm->control.running=false;
  menu_mouse_down=(firmware_vm.devices->state->ps2.buttons&1)!=0;
  /* Enable the translated keyboard in polling mode, with IRQs masked. */
  if(win_ps2_in(0x64)!=0xff){
   if(!win_ps2_out(0x64,0x60)||!win_ps2_out(0x60,0x64)){
#ifdef SYLE_BOOT_PERF
    resume_pending_s5=false;
#endif
    result=fmg_failed_step(vm,__LINE__);goto done;}
   for(unsigned i=0;i<64&&(win_ps2_in(0x64)&1);i++)(void)win_ps2_in(0x60);
   if(!win_ps2_out(0x60,0xf4)){
#ifdef SYLE_BOOT_PERF
    resume_pending_s5=false;
#endif
    result=fmg_failed_step(vm,__LINE__);goto done;}
  }
#ifdef SYLE_BOOT_PERF
  if(resuming||resume_pending_s5){
   const uint64_t final_hash=resuming?resume_hash:resume_pending_hash;
   log_text("FMG.RESUME same_guest=1 generation=");log_hex(vm->control.generation);log_text(" entries_unchanged=");log_hex(vm->control.entries_at_stop);log_text(" state_hash=");log_hex(final_hash);log_text("\n");
   resume_pending_s5=false;vm->control.paused=false;
  }
#else
  if(resuming){
   log_text("FMG.RESUME same_guest=1 generation=");log_hex(vm->control.generation);log_text(" entries_unchanged=");log_hex(vm->control.entries_at_stop);log_text(" state_hash=");log_hex(resume_hash);log_text("\n");
   vm->control.paused=false;
  }
#endif
  result=SYLE_GUEST_POWERED_OFF;goto done;
 }
#else
 result=fmg_run_vm(vm,resuming);
#endif
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(!result && (vm->platform_control.reboot||power_on)){
  if(!pci_pt_quiesce_restart()){result=fmg_failed_step(vm,__LINE__);goto done;}
#ifdef SYLE_BOOT_PERF
  perf_usb_commands();
#endif
  log_text(power_on?"FMG.POWER_ON previous_generation=":"FMG.RESTART requested generation=");log_hex(vm->control.generation);
  if(!power_on&&win_restart_host){
   log_text(" target=host\n");host_log_checkpoint();
   __asm__ volatile("outb %0,%1"::"a"((uint8_t)6),"Nd"((uint16_t)0xcf9):"memory");
   for(;;)__asm__ volatile("cli;hlt");
  }
  log_text(" target=guest\n");
  uint64_t profile=SYLE_GUEST_BOOT_PROFILE;
#ifdef SYLE_NESTED_VMX
  if(vm->nested_enabled)profile=SYLE_GUEST_NESTED_BOOT_PROFILE;
#endif
  fmg_leave(&saved);
  win_warm_restart=true;
  result=fmg_release(ctx)||fmg_prepare(ctx,profile);
  win_warm_restart=false;
  return result;
 }
#endif
#ifdef SYLE_RUNTIME_SMP
 if(!result&&vm->bsp_halted&&!vm->reported_halt){
  unsigned halted=1;
  for(unsigned i=0;i+1<FW_CPU_COUNT;i++){
   const struct firmware_ap_cpu *ap=&vm->aps[i];
   if(ap->starts&&ap->last_reason==12&&!ap->initialized&&!ap->runnable&&!ap->halt_if)halted++;
  }
  if(halted==FW_CPU_COUNT){
   vm->reported_halt=true;
   log_text("FMG.L1_HALTED cpus=");log_hex(halted);log_text("\n");
  }
 }
#endif
#ifdef SYLE_FIRMWARE_GRAPHICS
 if(!result&&!firmware_display_present(vm->memory,&vm->devices->state->firmware_config.graphics,vm->bsp.firmware_apic.reference,false))result=fmg_failed_step(vm,__LINE__);
#endif
#ifdef SYLE_BOOT_PERF
 if(!result)perf_poll();
#endif
 if(!result&&resuming){
  log_text("FMG.RESUME same_guest=1 generation=");log_hex(vm->control.generation);log_text(" entries_unchanged=");log_hex(vm->control.entries_at_stop);log_text(" state_hash=");log_hex(resume_hash);log_text("\n");
  vm->control.paused=false;
 }
 vm->control.running=result==0;
 done:if(vm->bsp.state.host_dirty||(host_pool.bsp.control.vmxe_changed&&!safe()))fatal();fmg_leave(&saved);return result;
}
static int fmg_stop(void*ctx){
 if(ctx!=&firmware_vm)return 1;
 struct firmware_vm *vm=ctx;
 struct host_context saved=fmg_enter();int result=0;
 if(vm->bsp.state.host_dirty||(host_pool.bsp.control.vmxe_changed&&!safe()))fatal();
 if(vm->control.prepared&&!vm->control.failed&&!vm->control.paused){
#ifdef SYLE_BOOT_PERF
  if(!persistent_drain(vm)){result=1;vm->control.failed=true;goto done;}
#endif
#ifdef SYLE_NESTED_VMX
  nested_drop_all(true);
#endif
  if(
#ifdef SYLE_FIRMWARE_GRAPHICS
   !firmware_display_present(vm->memory,&vm->devices->state->firmware_config.graphics,vm->bsp.firmware_apic.reference,true)||
#endif
   !firmware_vm.devices->backing.store.flush(firmware_vm.devices->backing.store.ctx)||!fmg_snapshot(vm,&vm->control.stop_hash)||
   (vm->control.running&&!syle_uefi_machine_quiesce())){result=1;vm->control.failed=true;goto done;}
  vm->control.entries_at_stop=fmg_observed;vm->control.paused=true;
  vm->control.running=false;
  log_text("FMG.STOP generation=");log_hex(vm->control.generation);log_text(" entries=");log_hex(fmg_observed);log_text(" state_hash=");log_hex(vm->control.stop_hash);log_text(" running=0 retained=1\n");
 }else if(vm->control.running){
  if(!syle_uefi_machine_quiesce()){result=1;vm->control.failed=true;goto done;}
  vm->control.running=false;
 }
 done:fmg_leave(&saved);return result;
}
static int fmg_release(void*ctx){
 if(ctx!=&firmware_vm)return 1;
 struct firmware_vm *vm=ctx;
 struct host_context saved=fmg_enter();int result=1;
 if(vm->bsp.state.host_dirty||(host_pool.bsp.control.vmxe_changed&&!safe()))fatal();
 if(!vm->control.owned){
  struct fwm_cpp_info memory_info;
  if(!fwm_cpp_query(vm->memory,&memory_info)||fwm_cpp_can_reset(vm->memory,false)){result=0;goto done;}
  /* A retained bank survives the warm release/prepare gap. If prepare is
   * rejected before setting owned (for example, exhausted generation), the
   * next release must still close that bank and its device dependencies. */
  vm->control.owned=true;vm->control.failed=true;
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
  win_warm_restart=false;
#endif
 }
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(win_warm_restart){
  struct fwm_cpp_info memory_info;
  if(!fwm_cpp_query(vm->memory,&memory_info))goto done;
  /* A partially applied warm reset is not another retained restart. Close
   * the retained devices/DMA domain before retrying backing reclamation. */
  if(memory_info.phase==fwm_cpp_failed||memory_info.phase==fwm_cpp_closing||
     memory_info.phase==fwm_cpp_quarantined)win_warm_restart=false;
 }
#endif
#ifdef SYLE_BOOT_PERF
 if(!persistent_drain(vm))goto done;
#endif
 if(vm->devices->backing.pending||vm->devices->backing.servicing||
    (vm->devices->state&&vm->devices->state->block_work.active))goto done;
 /* All operations are synchronous; no vCPU or producer is in flight. Disk
  * close failures retain ownership before any backing RAM can be released. */
#ifdef SYLE_FIRMWARE_PERSISTENT
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(!win_warm_restart)
#endif
 if((pci_pt_active()||host_dma_active())&&!pci_pt_shutdown())goto done;
#endif
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(!win_warm_restart)
#endif
 if(vm->devices->backing.store.sectors&&!persistent_store_close(vm))goto done;
#ifdef SYLE_RUNTIME_SMP
 log_text("FMG.SMP_CLOCK scaled_ap_slots=");log_hex(vm->smp.scaled_ap_slots);
 log_text(" idle_bsp_skips=");log_hex(vm->smp.idle_bsp_skips);log_text("\n");
#endif
#ifdef SYLE_TRACE_L1_LATENCY
 for(unsigned id=0;id<FW_CPU_COUNT;id++){
  const struct l1_latency *t=&l1_latency[id];
  if(!t->end)continue;
  log_text("L1.LAT cpu=");log_hex(id);log_text(" span=");log_hex(t->end-t->begin);
  log_text(" ready_wait=");log_hex(t->wait);log_text(" ready_max=");log_hex(t->wait_max);
  log_text(" slots=");log_hex(t->slots);log_text(" pauses=");log_hex(t->pauses);
  log_text(" poll_max=");log_hex(t->poll_delay_max);log_text(" inject_max=");log_hex(t->inject_delay_max);
  log_text(" irqs=");log_hex(t->irqs);log_text(" irq_tail=");log_hex(t->last_irq?t->end-t->last_irq:0);
  log_text(" periodic=");log_hex(t->timer_periodic);log_text(" oneshot=");log_hex(t->timer_oneshot);
  log_text(" blocked_age=");log_hex(t->blocked_age);log_text(" blocked_gate=");log_hex(t->blocked_gate);
  log_text(" blocked_rip=");log_hex(t->blocked_rip);log_text(" blocked_exit=");log_hex(t->blocked_exit);
  log_text(" blocked_mmio=");log_hex(t->blocked_operand);
  log_text("\n");
 }
#endif
#ifdef SYLE_NESTED_VMX
 nested_drop_all(false);
#endif
#ifdef SYLE_GUEST_SMP
#ifdef SYLE_HOST_PARALLEL
 if(!fmp_release_vcpus())goto done;
 for(unsigned id=1;id<FMP_HOST_CPUS;id++)
  if(host_pool.aps[id-1].session.host.cpu.active&&!fmp_call(id,FMP_RELEASE_VMCS,0,0))goto done;

#else
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  uint64_t page=vm->aps[id-1].page;
  if(page&&(!host_pool.bsp.ops.vmclear(host_pool.bsp.ops.context,page)||!release(0,page)))fatal();
  vm->aps[id-1].page=0;
 }
#endif
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
#ifdef SYLE_WINDOWS_GUEST
  if(!vcpu_tpr_release(&vm->aps[id-1].execution.tpr,pmm_free_page))goto done;
#endif
  if(!syle_vm_close_cpu(id,&vm->aps[id-1].execution.state))goto done;
  vm->aps[id-1]=(struct firmware_ap_cpu){0};
 }
 vm->smp=(__typeof__(vm->smp)){0};
 vm->selected_ap=1;
#endif
#ifdef SYLE_FAST_REFERENCE
 uint64_t ref_reads=host_pool.reference_clock.fast_reads;
 if(!m2_hv_ref_stop(&clock_source))goto done;
#endif
 if(host_pool.bsp.host.cpu.active&&!lvh_release_vmcs(&host_pool.bsp.host))goto done;
 if(!syle_vm_close_cpu(0,&vm->bsp.state))goto done;
#ifdef SYLE_WINDOWS_GUEST
#ifdef SYLE_WINDOWS_EXIT_PROFILE
#ifdef SYLE_HOST_PARALLEL
 for(unsigned id=0;id<FW_CPU_COUNT;id++){
  if(win_lists[id].page&&!pmm_free_page(win_lists[id].page))goto done;
  win_lists[id].page=0;win_lists[id].active=NULL;
 }
#endif
#endif
 if(!vcpu_tpr_release(&vm->bsp.tpr,pmm_free_page))goto done;
#endif
#ifdef SYLE_FIRMWARE_GRAPHICS
 struct fdp_stats display=firmware_display_stats();firmware_display_revoke();
 log_text("GFX.RELEASE generation=");log_hex(vm->control.generation);log_text(" configs=");log_hex(vm->devices->state?vm->devices->state->firmware_config.graphics.configurations:0);log_text(" dma=");log_hex(vm->devices->state?vm->devices->state->firmware_config.graphics.transfers:0);log_text(" frames=");log_hex(display.frames);log_text(" pixels=");log_hex(display.pixels);log_text(" last_hash=");log_hex(display.last_hash);log_text(" scanout_revoked=");log_hex(!firmware_display_stats().active);log_text("\n");
#endif
 if(vm->devices->backing.pending||vm->devices->backing.servicing||
    (vm->devices->state&&vm->devices->state->block_work.active))goto done;
 vfr_abort(&firmware_vm.devices->disk_ram);
 if(vm->devices->state)vm->devices->state->disk_attached=false;
#ifdef SYLE_FIRMWARE_PERSISTENT
 uint64_t disk_reads=vm->devices->disk?vm->devices->disk->reads:0;
 uint64_t disk_writes=vm->devices->disk?vm->devices->disk->writes:0;
 uint64_t disk_flushes=vm->devices->disk?vm->devices->disk->flushes:0;
#endif
 struct fwm_cpp_info mem_info={0};
 const bool mem_queried=fwm_cpp_query(vm->memory,&mem_info);
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(win_warm_restart){
  if((!mem_queried||mem_info.phase!=fwm_cpp_retained)&&!fwm_cpp_retain(vm->memory))goto done;
  vm->vm_handle=(struct syle_vm_handle){0};
  if(!syle_vm_unbind_devices())goto done;
  firmware_vm_bind_devices(vm,0);
  if(!syle_uefi_machine_reap())goto done;
  vm->control.owned=vm->control.prepared=vm->control.running=vm->control.paused=false;result=0;goto done;
 }
#endif
 if((!mem_queried||mem_info.phase!=fwm_cpp_closed)&&!fwm_cpp_release(vm->memory))goto done;
 if(pmm_get_stats().allocated_pages!=vm->control.baseline_pages){log_text("FMG.RELEASE page_balance_failed\n");goto done;}
 if(!syle_vm_unbind_devices())goto done;
 firmware_vm_bind_devices(vm,0);
 if(!syle_uefi_machine_reap())goto done;
#ifdef SYLE_HOST_PARALLEL
 fmp_report();
#endif
 observation_deferred=false;observation_finished=true;console_sample_quiet=false;
#ifdef SYLE_FAST_REFERENCE
 log_text("FMG.HOST_REFERENCE fast_reads=");log_hex(ref_reads);log_text("\n");
#endif
#ifdef SYLE_TRACE_L2_CLOCK
 nested_clock_report();
#endif
#ifdef SYLE_WINDOWS_EXIT_PROFILE
 log_text("FMG.WINDOWS_PROFILE hpet_exits=");log_hex(win_exit_profile[0].count);
 log_text(" hpet_100ns=");log_hex(win_exit_profile[0].ticks);
 log_text(" pause_exits=");log_hex(win_exit_profile[1].count);
 log_text(" pause_100ns=");log_hex(win_exit_profile[1].ticks);log_text("\n");
#endif
 log_text("FMG.RELEASE generation=");log_hex(vm->control.generation);log_text(" pages_baseline=");log_hex(vm->control.baseline_pages);log_text(" pages_after=");log_hex(pmm_get_stats().allocated_pages);
 log_text(" vmx_active=");log_hex(host_pool.bsp.host.cpu.active);log_text(" vmxon=");log_hex(host_pool.bsp.host.cpu.page);log_text(" vmcs=");log_hex(host_pool.bsp.host.vmcs.page);log_text(" ept_released=");log_hex(!vm->memory->prepared);log_text(" adapter_revoked=");log_hex(!firmware_vm.devices->disk_ram.active);
 log_text(" reads=");log_hex(disk_reads);log_text(" writes=");log_hex(disk_writes);log_text(" flushes=");log_hex(disk_flushes);log_text(" irq5=");log_hex(vm->bsp.legacy_pic.irq5_receipts);
 log_text(" rx_sent=");log_hex(vm->control.rx_sent);log_text(" rx_delivered=");log_hex(vm->control.rx_delivered);log_text(" tx_produced=");log_hex(vm->control.tx_produced);log_text(" tx_received=");log_hex(vm->control.tx_received);
 log_text(" trace_failed=");log_hex(observation_trace.failed);log_text(" trace_dropped=");log_hex(observation_trace.dropped_bytes);log_text(" trace_encoded=");log_hex(observation_trace.encoded_bytes);log_text(" trace_summary_only1\n");
 vm->control.owned=vm->control.prepared=vm->control.running=vm->control.paused=false;result=0;
 done:fmg_leave(&saved);return result;
}
static int fmg_send(void*ctx,uint8_t b){
 if(!ctx)return -SYLE_GUEST_EBACKEND;
 return firmware_control_send(&((struct firmware_vm*)ctx)->control,b);
}
static int fmg_recv(void*ctx){
 if(!ctx)return -SYLE_GUEST_EBACKEND;
 return firmware_control_recv(&((struct firmware_vm*)ctx)->control);
}
static int fmg_space(void*ctx){
 if(!ctx)return -SYLE_GUEST_EBACKEND;
 return firmware_control_space(&((struct firmware_vm*)ctx)->control);
}
static const struct guest_backend fmg_ops={fmg_prepare,fmg_start,fmg_stop,fmg_release,fmg_send,fmg_recv,fmg_space};
bool firmware_managed_install(void){
 if(firmware_vm.control.installed||!disk_bytes||!hv_management_register(&fmg_ops,&firmware_vm,&fmg_resources,&host_pool))return false;
 /* Keep the large VM object in zero-initialized storage. Install precedes
  * host AP startup and every management operation. */
 const struct syle_host_lane_access access={&host_pool,fmg_lane_read,fmg_lane_write};
#ifdef SYLE_HOST_PARALLEL
 const unsigned lane_count=1+HOST_AP_LIMIT;
#else
 const unsigned lane_count=1;
#endif
 if(!syle_hv_bind_lane_access(lane_count,&access))return false;
 const struct vm_run_ops execution={&firmware_vm,fmg_begin_run,{fmg_service_cycle,fmg_schedule_peers,fmg_run_primary,fmg_clock_burst,fmg_complete_peers,fmg_dispatch_primary},3};
 if(!syle_vm_bind_execution(&execution,64))return false;
 firmware_vm.selected_ap=1;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL) && !defined(SYLE_RUNTIME_SMP)
 firmware_vm.vcpu_count=0;
#else
 firmware_vm.vcpu_count=SYLE_GUEST_VCPU_COUNT;
#endif
#ifdef SYLE_NESTED_VMX
 firmware_vm.nested_current=firmware_vm.nested;
#endif
 firmware_vm.control.installed=true;
 log_text("FMG.BACKEND_INSTALLED fixed_UEFI_writable_disk_profile1\n");return true;
}
