/* End-of-translation-unit lifecycle adapter for the frozen firmware engine. */
#undef log_text
#undef log_hex
#include "firmware_managed.h"
#ifdef SYLE_FIRMWARE_GRAPHICS
#include "firmware_display.h"
#endif
#ifdef SYLE_M2_NESTED
static void nested_irq0_report(void){
 log_text("NESTED.irq0 samples=");log_hex(nested_current->irq0_cost.samples);
 log_text(" ticks_100ns=");log_hex(nested_current->irq0_cost.elapsed);
 log_text(" at_least_4ms=");log_hex(nested_current->irq0_cost.over_period);
 log_text(" l1_vmx_ops=");log_hex(nested_current->irq0_cost.ops_total);log_text("\n");
}
#endif
#include "guest_control.h"
#include "ring3.h"
#include "managed_host_context.h"
static struct {
 bool installed,owned,prepared,running,failed,paused;
 uint64_t generation,baseline_pages,entries_at_stop,stop_hash;
 uint64_t rx_sent,rx_delivered,tx_produced,tx_received;
 unsigned rx_head,rx_count,tx_head,tx_count;
 uint8_t rx[16],tx[4096];
} fmg;
#ifdef SYLE_BOOT_PERF
static const char *disk_job_failure;
static void persistent_job(void){
 if(usb_checkpoint_pending){
  usb_checkpoint_pending=false;
  usb_checkpoint_failed=!syle_xhci_dump_log();
 }else if(usb_shutdown_barrier&&!disk_state.pending){
  usb_shutdown_barrier=false;
  if(!persistent_store.flush(persistent_store.ctx)){disk_job_failure="shutdown_flush";disk_state.failed=true;}
  else{
   log_text("FMG.S5_DISK_FLUSHED\n");
   usb_checkpoint_pending=true;
  }
 }else{
  uint64_t start=fmp_tsc();
  if(vrwt_service_one(&disk_state)<0){
   disk_job_failure="virtqueue";disk_state.failed=true;
  }else if(!persistent_irq(vrwt_irq(&disk_state))){
   disk_job_failure="completion_irq";disk_state.failed=true;
  }
  uint64_t ticks=fmp_tsc()-start;
  perf_disk_ticks+=ticks;
  if(ticks>perf_disk_max)perf_disk_max=ticks;
 }
}
#include "firmware_boot_perf.inc"
#endif
static void fmg_emit(uint8_t b){
 if(fmg.tx_count==sizeof fmg.tx){fmg_io_failed=true;return;}
 fmg.tx[(fmg.tx_head+fmg.tx_count)%sizeof fmg.tx]=b;fmg.tx_count++;fmg.tx_produced++;
}
static bool fmg_input(void){
 (void)disk_input; /* The managed profile never consumes the host serial port. */
 if(!fmg.rx_count)return true;
 uint8_t b=fmg.rx[fmg.rx_head];
 if(disk_pic_active){
  if(disk_legacy.uart.uart.rc)return true;
  bool accepted=false;if(!lpd_send(&disk_legacy,b,&accepted)||!accepted)return false;
  disk_rx_sent++;
 }else{
  if(!console_state.command||console_state.uart.rc||(console_state.uart.mcr&16))return true;
  if(!fcon_receive(&console_state,b))return false;
 }
 fmg.rx_head=(fmg.rx_head+1)%sizeof fmg.rx;fmg.rx_count--;fmg.rx_delivered++;return true;
}
static uint64_t fmg_root(void*x){(void)x;uint64_t v;__asm__ volatile("mov %%cr3,%0":"=r"(v));return v;}
static void fmg_set_root(void*x,uint64_t v){(void)x;__asm__ volatile("mov %0,%%cr3"::"r"(v):"memory");}
static struct mhc_selectors fmg_selectors(void*x){(void)x;struct mhc_selectors s;__asm__ volatile("mov %%ds,%0;mov %%es,%1;mov %%ss,%2":"=r"(s.ds),"=r"(s.es),"=r"(s.ss));return s;}
static void fmg_set_selectors(void*x,struct mhc_selectors s){(void)x;__asm__ volatile("mov %0,%%ds;mov %1,%%es;mov %2,%%ss"::"r"(s.ds),"r"(s.es),"r"(s.ss):"memory");}
static const struct mhc_ops fmg_context_ops={0,fmg_root,fmg_set_root,fmg_selectors,fmg_set_selectors};
static struct mhc_saved fmg_enter(void){
 struct mhc_saved s={0};
 if(!mhc_enter(&s,&fmg_context_ops,paging_root()))fatal();
#ifdef SYLE_M2_HOST_PARALLEL
 if(!FW_QUIESCENT())fatal();
#endif
 return s;
}
static void fmg_leave(struct mhc_saved*s){if(!mhc_leave(s,&fmg_context_ops))fatal();}
#ifdef SYLE_M2_WINDOWS
/* Inspect a stopped Windows queue before teardown. Read only ring metadata
 * and the request header, even when the transport has revoked its adapter. */
static void fmg_windows_queue_failure(void){
 uint64_t qualification;
 if(!disk_state.pfn)return;
 /* A secondary CPU may have submitted the failed request while the BSP
  * exited for its timer. Its VMCS does not describe the queue access. */
 if(!disk_state.failed && (!host.active||!rd(0x6400,&qualification)||
    qualification!=(((uint64_t)disk_state.bar+16)<<16|1)))return;
 uint64_t base=(uint64_t)disk_state.pfn<<12;
 uint16_t avail,used,head;
 log_text("FMG.DISK_NOTIFY device_failed=");log_hex(disk_state.failed);
 log_text(" backend_failure_line=");log_hex(disk_state.backend.failure_line);
 log_text(" adapter_active=");log_hex(disk_ram.active);
 log_text(" last_index=");log_hex(disk_state.backend.index);
 if(!fwm_read_ram(&mem,base+2050,&avail,2)||!fwm_read_ram(&mem,base+4098,&used,2))return;
 log_text(" avail=");log_hex(avail);log_text(" used=");log_hex(used);log_text("\n");
 if(avail==used||!fwm_read_ram(&mem,base+2052+2*(used%128),&head,2))return;
 bool seen[128]={0};
 for(unsigned i=0;head<128&&!seen[head];i++){
  struct {uint64_t addr;uint32_t length;uint16_t flags,next;} desc;
  if(!fwm_read_ram(&mem,base+16*head,&desc,sizeof desc))return;
  seen[head]=true;
  log_text(" desc=");log_hex(head);log_text(" addr=");log_hex(desc.addr);
  log_text(" length=");log_hex(desc.length);log_text(" flags=");log_hex(desc.flags);
  if(!i&&desc.length==16&&!(desc.flags&2)){
   struct {uint32_t kind,reserved;uint64_t sector;} header;
   if(fwm_read_ram(&mem,desc.addr,&header,sizeof header)){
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
bool kernel_debug_read_guest_entry(uint64_t gpa,uint64_t *entry){
 return fwm_read_ram(&mem,gpa,entry,sizeof *entry);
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
static bool debug_pf_exit(unsigned id,struct lvn_context *cpu,uint64_t address){
 uint64_t info,error,vector,event,cs,flags;
 if(!rd(0x4404,&info)||info!=0x80000b0e||!rd(0x4406,&error)||error>UINT32_MAX||
    !rd(0x4408,&vector)||(vector&(1u<<31))||!rd(0x4016,&event)||(event&(1u<<31))||
    !rd(0x0802,&cs)||!rd(0x6820,&flags))return false;
 if(kernel_debug_pf_armed() && !address && !(cs&3) && !(error&0x16)){
  kernel_debug_pf_hit();
  pf_stop=(__typeof__(pf_stop)){id,address,error,cpu};
  kernel_debug_stop("L1 kernel read page fault",fmg_debug_pf_snapshot);
  pf_stop.cpu=0;
 }
 if(!wr(0x6820,flags|0x10000)||!wr(0x4018,error)||!wr(0x401a,0)||
    !wr(0x4016,0x80000b0e))return false;
 cpu->cr2=address;
 debug_pf[id].error=error;
 debug_pf[id].pending=true;
 return true;
}
#endif
static unsigned fmg_debug_failure_line;
static void fmg_debug_failed_step(void){
 log_text("source line=");log_hex(fmg_debug_failure_line);
 log_text("managed exit reason=");log_hex(fmg_reason);
 if(host.active){
  fmg_debug_vm_field("guest RIP=",0x681e);
  fmg_debug_vm_field("guest CR3=",0x6802);
  fmg_debug_vm_field("exit qualification=",0x6400);
 }
}
#ifdef SYLE_KERNEL_DEBUG_NESTED
static void fmg_debug_trace_cr0(struct nested_l1_context *ctx,bool entering){
 log_text(entering?"KDB.CR0 ENTER cpu=":"KDB.CR0 EXIT cpu=");log_hex(ctx-nested_contexts);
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
 const struct nested_l1_context *ctx=nested_current;
 log_text("L1 vCPU=");log_hex(ctx-nested_contexts);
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
 if(syle_xhci_dump_log())return;
#if defined(SYLE_M2_HOST_PARALLEL) && defined(SYLE_M2_WINDOWS)
 extern void firmware_save_crash_log(void);
 firmware_save_crash_log();
#endif
}
static int fmg_failed_step(unsigned line){
 extern void log_output_mode(unsigned);
 log_output_mode(0);
 fmg.failed=true;console_sample_quiet=false;
#ifdef SYLE_M2_NESTED
 for(unsigned i=0;nested_enabled&&i<FW_CPU_COUNT;i++){
  const struct nested_l1_context *ctx=&nested_contexts[i];
  /* Reflection can consume the prepared entry before host-state checks fail. */
  if(!ctx->vmcs.prepared&&!(ctx==nested_current&&ctx->entry.stage&&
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
 if(nested_enabled){log_text("NESTED.last_field=");log_hex(nested_current->last_field);log_text("\n");}
#endif
#ifdef SYLE_M2_DUAL_VCPU
 log_text("FMG.LAPIC svr_writes=");log_hex(firmware_smp.svr_changes);log_text(" svr=");log_hex(firmware_smp.bsp_linux.irq.svr);log_text(" pic=");log_hex(disk_pic_active);log_text("\n");
#ifdef SYLE_M2_WINDOWS
 if(firmware_ap.last_reason==31||firmware_ap.last_reason==32){
  log_text("FMG.AP_MSR cpu=");log_hex(firmware_ap_id);
  log_text(" msr=");log_hex((uint32_t)firmware_ap.native.gpr[2]);log_text("\n");
 }
#endif
 log_text("FMG.AP id=");log_hex(firmware_ap_id);log_text(" entries=");log_hex(firmware_ap.entries);log_text(" init_count=");log_hex(firmware_ap.starts);log_text(" reason=");log_hex(firmware_ap.last_reason);log_text(" rip=");log_hex(firmware_ap.last_rip);log_text(" qual=");log_hex(firmware_ap.last_qual);log_text(" cr0=");log_hex(firmware_ap.mode.cr0);log_text(" cr4=");log_hex(firmware_ap.mode.cr4);log_text(" efer=");log_hex(firmware_ap.mode.efer);log_text(" operand=");log_hex(firmware_ap.last_operand);log_text(" mmio_value=");log_hex(firmware_ap.mmio_value);log_text(" icr=");log_hex(firmware_smp.icr_low);log_text("\n");
#endif
#ifdef SYLE_M2_WINDOWS
 if(disk_state.failed||fmg_reason==30)fmg_windows_queue_failure();
 log_text("FMG.WINDOWS irq_handoff=");log_hex(windows_irq.active);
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
 log_text(" disk_bar=");log_hex(disk_state.bar);
 log_text(" disk_command=");log_hex(disk_state.command);
 log_text(" disk_status=");log_hex(disk_state.status);
 log_text(" disk_pfn=");log_hex(disk_state.pfn);
 log_text(" cmos_index=");log_hex(cmos.rtc.index);
 log_text(" ioapic_selector=");log_hex(windows_irq.io.selector);
 log_text(" firmware_timer_masked=");log_hex(irq_session.owner.masked);
 log_text(" firmware_timer_pending=");log_hex(irq_session.owner.pending);
 log_text(" firmware_timer_isr=");log_hex(irq_session.owner.in_service);
 log_text(" irq_staged=");log_hex(windows_irq.staged);log_text(" irq_accepted=");log_hex(windows_irq.accepted);
 log_text(" lapic_eois=");log_hex(windows_irq.eois);
 log_text(" hpet_irq_enabled=");log_hex(firmware_hpet.irq.enabled);
 log_text(" rax=");log_hex(native.gpr[0]);log_text(" rdx=");log_hex(native.gpr[3]);log_text("\n");
#endif
 log_text("FMG.STEP_FAILED generation=");log_hex(fmg.generation);log_text(" line=");log_hex(line);
 log_text(" exits=");log_hex(fmg_observed);log_text(" reason=");log_hex(fmg_reason);
 if(fmg_reason==31||fmg_reason==32){log_text(" guest_msr=");log_hex((uint32_t)native.gpr[2]);
  if(fmg_reason==32){log_text(" guest_value=");log_hex(((uint64_t)(uint32_t)native.gpr[3]<<32)|(uint32_t)native.gpr[0]);}}
 if(host.active){uint64_t v=0;rd(0x681e,&v);log_text(" rip=");log_hex(v);rd(0x6400,&v);log_text(" qual=");log_hex(v);if(fmg_reason==48&&rd(0x2400,&v)){log_text(" gpa=");log_hex(v);
#ifdef SYLE_M2_DUAL_VCPU
 log_text(" rsi=");log_hex(native.gpr[4]);
#endif
}}
#ifdef SYLE_M2_WINDOWS
 if(host.active){
  uint64_t rip,qual,value;
  if(rd(0x681e,&rip)){
   uint8_t bytes[15];size_t count=io_instruction_fetch(rip,bytes);
   log_text(" instruction_bytes=");log_hex(count);
   for(size_t i=0;i<count&&i<6;i++){log_text(" byte=");log_hex(bytes[i]);}
  }
  if(fmg_reason==28&&rd(0x6400,&qual)&&vcpu_reg_read(native.gpr,(qual>>8)&15,&value)){
   log_text(" cr_operand=");log_hex(value);
   if((qual&15)==4){
    log_text(" guest_cr4=");log_hex(mode.cr4);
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
 if(disk_state.failed){
  log_text("FMG.DISK_FAILED stage=");log_text(disk_job_failure?disk_job_failure:"transport");
  log_text(" backend_line=");log_hex(disk_state.backend.failure_line);
  log_text(" index=");log_hex(disk_state.backend.index);
  syle_xhci_report_failure();
  log_text("\n");
 }
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
 fmg_dump_failure_log();
#endif
#ifdef SYLE_KERNEL_DEBUG
 fmg_debug_failure_line=line;
 kernel_debug_stop("managed VM step failed",fmg_debug_failed_step);
#endif
 return 1;
}
static uint64_t fmg_hash(uint64_t h,const void*p,size_t n){const uint8_t*b=p;for(size_t i=0;i<n;i++){h^=b[i];h*=UINT64_C(1099511628211);}return h;}
/* A diagnostic integrity digest, not a cryptographic security claim. Includes
 * all owned guest RAM, exact current VMCS fields, GPRs and saved guest FX/MSRs.
 * No sampling, dispatch, clock advancement or event mutation occurs here. */
static bool fmg_snapshot(uint64_t*out){
 if(!out||!host.ready||!host.active||!mem.prepared||!safe()||lvn_armed_rip||
 (disk_pic_active&&disk_pic_run.inflight)||irq_session.active_attempt)return false;
 uint64_t current=UINT64_MAX;unsigned char bad;
 __asm__ volatile("vmptrst %1;setna %0":"=qm"(bad),"=m"(current)::"cc","memory");
 if(bad||current!=host.vmcs_page)return false;
 uint64_t h=UINT64_C(1469598103934665603);
 h=fmg_hash(h,&current,sizeof current);h=fmg_hash(h,&mem.eptp,sizeof mem.eptp);
 const uint32_t fields[]={0x681e,0x681c,0x6820,0x6800,0x6802,0x6804,0x2806,0x680e,0x6810,0x0802,0x0804,0x4816,0x4818,0x4016,0x4018,0x401a,0x4824,0x4826,0x4002,0x401e,0x201a};
 for(unsigned i=0;i<sizeof fields/sizeof*fields;i++){uint64_t v;if(!rd(fields[i],&v))return false;h=fmg_hash(h,&v,sizeof v);}
 h=fmg_hash(h,native.gpr,sizeof native.gpr);h=fmg_hash(h,&native.resume,sizeof native.resume);h=fmg_hash(h,&state.guest,sizeof state.guest);
 for(unsigned p=0;p<FWM_RAM_PAGES;p++){
  if(!fwm_owned_page(&mem,mem.ram[p]))return false;
  const void*v=mem.owner.map(mem.owner.context,mem.ram[p]);if(!v)return false;
  h=fmg_hash(h,v,4096);
 }
 for(unsigned p=0;p<mem.flash_pages;p++){
  if(!fwm_owned_page(&mem,mem.flash[p]))return false;
  const void*v=mem.owner.map(mem.owner.context,mem.flash[p]);if(!v)return false;h=fmg_hash(h,v,4096);
 }
 for(unsigned p=0;p<FWM_TABLE_PAGES;p++)if(mem.tables[p]){
  if(!fwm_owned_page(&mem,mem.tables[p]))return false;
  const void*v=mem.owner.map(mem.owner.context,mem.tables[p]);if(!v)return false;h=fmg_hash(h,v,4096);
 }
#define HASH(x) h=fmg_hash(h,&x,sizeof x)
#ifdef SYLE_M2_WINDOWS
 uint64_t pat;if(!rd(0x2804,&pat))return false;
 HASH(pat);HASH(mem.win_msrs);HASH(windows_irq);HASH(native.guest_dr6);
#endif
#ifdef SYLE_M2_NESTED
 HASH(nested_enabled);
 if(nested_enabled)for(unsigned i=0;i<FW_CPU_COUNT;i++){
  HASH(nested_contexts[i].vmcs);HASH(nested_contexts[i].parked_vmcs);HASH(nested_contexts[i].entry);
#if NESTED_L1_CPUS > 2
  HASH(nested_contexts[i].pause_backoff);
#endif
 }
#endif
#ifdef SYLE_M2_DUAL_VCPU
 HASH(firmware_smp);HASH(firmware_aps);
#ifdef SYLE_M2_RUNTIME_SMP
 HASH(firmware_bsp_halted);
#endif
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  firmware_ap_id=id;
  bool ap_ok=firmware_ap.page&&FW_SWITCH(host.vmcs_page,firmware_ap.page);
  if(ap_ok){
   for(unsigned i=0;i<host.plan.count;i++){
    uint64_t value;
    if(!rd(host.plan.fields[i].encoding,&value)){ap_ok=false;break;}
    h=fmg_hash(h,&value,sizeof value);
   }
   if(!FW_SWITCH(firmware_ap.page,host.vmcs_page))fatal();
  }
  firmware_ap_id=1;
  if(!ap_ok)return false;
 }
#endif
#if defined(SYLE_M2_DUAL_VCPU) || defined(SYLE_M2_WINDOWS)
 HASH(firmware_hpet);
#endif
 HASH(mode);HASH(irq_session);HASH(irq_window);HASH(halt_state);HASH(pause_state);HASH(active_apic);HASH(virtual_tsc);HASH(pci);HASH(cmos);HASH(fwcfg);HASH(debug_bank);HASH(disk_state);HASH(disk_legacy);HASH(disk_pic_run);HASH(disk_gp);HASH(disk_pit2);HASH(disk_debug_bank);
#undef HASH
 *out=h;return true;
}
/* Legal only after VMCLEAR/INVEPT/VMXOFF, store close and complete RAM release.
 * This is fresh-domain initialization, never a reset of live IRQ/VMCS owners. */
static void fmg_fresh_domain(void){
#define ZERO(x) x=(__typeof__(x)){0}
#if defined(SYLE_M2_DUAL_VCPU) || defined(SYLE_M2_WINDOWS)
 ZERO(firmware_hpet);
#ifdef SYLE_M2_WINDOWS
#ifdef SYLE_WINDOWS_EXIT_PROFILE
#ifdef SYLE_M2_HOST_PARALLEL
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
#ifdef SYLE_M2_NESTED
 ZERO(nested_current->irq0_cost);
#endif
#ifdef SYLE_TRACE_L2_CLOCK
 nested_clock_count=0;
 ZERO(nested_timer_counters[0]);ZERO(nested_timer_counters[1]);
#endif
 ZERO(debug_bank);ZERO(irq_session);ZERO(irq_route);ZERO(irq_window);ZERO(pause_state);ZERO(halt_state);halt_supported=false;halt_eois=halt_last_eoi_wake=0;
 pm_delay_seen=pm_delay_quiet=pm_delay_report=false;pm_delay_target=pm_delay_reads=pm_delay_pauses=pm_delay_quiet_exits=0;
 ZERO(svr_dirty);ZERO(apic_accessed);ZERO(vars_dirty);ZERO(vars_rom);ZERO(code_rom);ZERO(tpm_absent_transaction);ZERO(cache_transaction);cache_attempted=false;
#if defined(SYLE_M2_HOST_PARALLEL) && defined(SYLE_M2_WINDOWS)
 if(!win_warm_restart)
#endif
 {ZERO(mem);}
 ZERO(backend);ZERO(host);ZERO(native);ZERO(state);ZERO(state_ops);ZERO(ops);ZERO(mode);ZERO(cpu);ZERO(pci);ZERO(platform_id);ZERO(cmos);ZERO(cmos_index_guard);ZERO(cmos_alarm_guard);ZERO(cmos_rate_guard);ZERO(cmos_valid_guard);ZERO(fwcfg);ZERO(pic);ZERO(active_apic);ZERO(clock_source);ZERO(virtual_tsc);
 tsc_commits=rtc_data_reads=0;rtc_first_stack_done=false;ZERO(observation_trace);observation_deferred=observation_finished=console_sample_quiet=false;
 ZERO(console_state);console_count=0;ZERO(disk_state);ZERO(disk_ram);disk_notifies=disk_completions=0;ZERO(disk_microcode);ZERO(disk_pit2);disk_pit2_ready=false;ZERO(disk_debug_bank);ZERO(disk_legacy);ZERO(disk_pic_run);disk_legacy_ready=disk_pic_active=disk_pic_window=false;disk_pic_receipts=disk_irq0_receipts=disk_irq4_receipts=disk_irq5_receipts=disk_rx_sent=disk_rx_read=0;
 #ifdef SYLE_DEBUG_L1_PF
 for(unsigned i=0;i<FW_CPU_CAPACITY;i++)ZERO(debug_pf[i]);
#endif
 ZERO(disk_post);ZERO(disk_gp);
#if defined(SYLE_M2_HOST_PARALLEL) && defined(SYLE_M2_WINDOWS)
 if(!win_warm_restart)
#endif
 {ZERO(persistent_store);}
 persistent_cf9=0;persistent_reboot=false;persistent_cfb=0;
 saved_cr0=saved_cr3=saved_cr4=0;changed=false;fmg_observed=fmg_reason=0;fmg_io_failed=false;
 fmg.rx_head=fmg.rx_count=fmg.tx_head=fmg.tx_count=0;fmg.rx_sent=fmg.rx_delivered=fmg.tx_produced=fmg.tx_received=0;
#undef ZERO
}
static int fmg_prepare(void*ctx,uint64_t profile){
 (void)ctx;struct mhc_saved saved=fmg_enter();int result=1;
 if(fmg.owned||fmg.generation==UINT64_MAX)goto done;
#if defined(SYLE_M2_WINDOWS) && defined(SYLE_M2_HOST_PARALLEL)
 firmware_vcpus=fmp_host_cpus;
#endif
#ifdef SYLE_M2_RUNTIME_SMP
 uint64_t requested=profile>>SYLE_GUEST_CREATE_VCPU_SHIFT;
 profile&=SYLE_GUEST_CREATE_PROFILE_MASK;
 if(!requested)requested=SYLE_M2_VCPU_COUNT;
 if(requested>FW_CPU_CAPACITY)goto done;
#ifdef SYLE_M2_NESTED
 if(profile==SYLE_GUEST_NESTED_BOOT_PROFILE&&requested>NESTED_L1_CPUS)goto done;
#endif
#endif
#ifdef SYLE_M2_NESTED
 if(profile!=SYLE_GUEST_BOOT_PROFILE&&profile!=SYLE_GUEST_NESTED_BOOT_PROFILE)goto done;
 nested_enabled=profile==SYLE_GUEST_NESTED_BOOT_PROFILE;
#else
 if(profile!=SYLE_GUEST_BOOT_PROFILE)goto done;
#endif
#ifdef SYLE_M2_RUNTIME_SMP
 firmware_vcpus=(unsigned)requested;
 firmware_bsp_halted=firmware_reported_halt=false;
#endif
 fmg_fresh_domain();
#ifdef SYLE_FIRMWARE_GRAPHICS
 firmware_display_reset();
#endif
 fmg.owned=true;fmg.failed=false;fmg.paused=false;fmg.running=false;
#if defined(SYLE_M2_HOST_PARALLEL) && defined(SYLE_M2_WINDOWS)
 if(!win_warm_restart)
#endif
 fmg.baseline_pages=pmm_get_stats().allocated_pages;
 fmg.generation++;
#ifdef SYLE_BOOT_PERF
 perf_begin();
#endif
 if(!fmg_prepare_runtime()){
  fmg.failed=true;log_text("FMG.CREATE_FAILED stage=");log_hex(host.open_stage);log_text("\n");
  fmg_dump_failure_log();goto done;
 }
#ifdef SYLE_M2_DUAL_VCPU
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  log_text("FMG.AP parked vmcs=");log_hex(firmware_aps[id-1].page);
  log_text(" ept=");log_hex(mem.eptp);log_text(" cpu=");log_hex(id);log_text("\n");
 }
#endif
 fmg.prepared=true;result=0;
 log_text("FMG.CREATE generation=");log_hex(fmg.generation);log_text(" vmcs=");log_hex(host.vmcs_page);log_text(" ept=");log_hex(mem.eptp);log_text(" allocated_delta=");log_hex(pmm_get_stats().allocated_pages-fmg.baseline_pages);log_text("\n");
 syle_xhci_dump_log();
 done:fmg_leave(&saved);return result;
}
static int fmg_release(void *ctx);
#if defined(SYLE_M2_HOST_PARALLEL) && defined(SYLE_M2_WINDOWS)
static bool menu_mouse_down;
int firmware_power_menu_key(void){
 uint8_t status=win_ps2_in(0x64);
 if(status!=0xff&&(status&1)){
  uint8_t code=win_ps2_in(0x60);
  if(!(status&0xe0)&&(code==0x1c||code==0x02))return '1';
 }
 if(!syle_xhci_mouse_present())return -1;
 /* The xHCI mappings belong to the kernel address space. */
 struct mhc_saved saved=fmg_enter();
 uint8_t report[3];
 bool received=syle_xhci_mouse_read(report);
 fmg_leave(&saved);
 if(received){
  bool down=(report[0]&1)!=0,pressed=down&&!menu_mouse_down;
  menu_mouse_down=down;
  if(pressed)return '1';
 }
 return -1;
}
#endif
static int fmg_start(void*ctx){
 (void)ctx;struct mhc_saved saved=fmg_enter();int result=1;
 if(!fmg.prepared||fmg.failed||!safe())goto done;
 if(fmg.paused){
  uint64_t hash;if(fmg_observed!=fmg.entries_at_stop||!fmg_snapshot(&hash)||hash!=fmg.stop_hash){fmg_failed_step(__LINE__);goto done;}
  log_text("FMG.RESUME same_guest=1 generation=");log_hex(fmg.generation);log_text(" entries_unchanged=");log_hex(fmg_observed);log_text(" state_hash=");log_hex(hash);log_text("\n");fmg.paused=false;
 }
#if defined(SYLE_M2_HOST_PARALLEL) && defined(SYLE_M2_WINDOWS)
 /* Only an explicit START can enter here again after S5. */
#ifdef SYLE_BOOT_PERF
 static bool closing_s5,logging_poweroff;
 bool power_on=pci.pm.poweroff&&!closing_s5;
#else
 bool power_on=pci.pm.poweroff;
#endif
 result=pci.pm.poweroff?0:fmg_run_entries();
 if(!result&&!power_on&&pci.pm.poweroff){
#ifdef SYLE_BOOT_PERF
  if(persistent_uses_xhci){
   if(!closing_s5){
    log_text("FMG.S5_RECEIVED generation=");log_hex(fmg.generation);
    closing_s5=true;
    usb_checkpoint_pending=true;
    usb_shutdown_barrier=true;
   }
   if(!persistent_service()){result=fmg_failed_step(__LINE__);goto done;}
   if(persistent_busy())goto done;
  }else
#endif
  {
   log_text("FMG.S5_RECEIVED generation=");log_hex(fmg.generation);
   if(!persistent_store.flush(persistent_store.ctx)){result=fmg_failed_step(__LINE__);goto done;}
   log_text("FMG.S5_DISK_FLUSHED\n");
  }
#ifdef SYLE_BOOT_PERF
  if(!logging_poweroff)
#endif
  {
   if(!pci_pt_quiesce_restart()){result=fmg_failed_step(__LINE__);goto done;}
   firmware_display_revoke();
   extern void log_output_mode(unsigned);
   log_output_mode(0);
#ifdef SYLE_BOOT_PERF
   perf_usb_commands();
#endif
   log_text("FMG.POWER_OFF generation=");log_hex(fmg.generation);log_text("\n");
#ifdef SYLE_BOOT_PERF
   if(persistent_uses_xhci){
    usb_checkpoint_pending=true;logging_poweroff=true;goto done;
   }
#endif
  }
#ifdef SYLE_BOOT_PERF
  closing_s5=false;logging_poweroff=false;
#endif
  fmg.running=false;
  menu_mouse_down=(win_ps2.buttons&1)!=0;
  /* Enable the translated keyboard in polling mode, with IRQs masked. */
  if(win_ps2_in(0x64)!=0xff){
   win_ps2_out(0x64,0x60);win_ps2_out(0x60,0x64);
   for(unsigned i=0;i<64&&(win_ps2_in(0x64)&1);i++)(void)win_ps2_in(0x60);
   win_ps2_out(0x60,0xf4);
  }
  result=SYLE_GUEST_POWERED_OFF;goto done;
 }
#else
 result=fmg_run_entries();
#endif
#if defined(SYLE_M2_HOST_PARALLEL) && defined(SYLE_M2_WINDOWS)
 if(!result && (persistent_reboot||power_on)){
  if(!pci_pt_quiesce_restart()){result=fmg_failed_step(__LINE__);goto done;}
#ifdef SYLE_BOOT_PERF
  perf_usb_commands();
#endif
  log_text(power_on?"FMG.POWER_ON previous_generation=":"FMG.RESTART requested generation=");log_hex(fmg.generation);
  if(!power_on&&win_restart_host){
   log_text(" target=host\n");syle_xhci_dump_log();
   __asm__ volatile("outb %0,%1"::"a"((uint8_t)6),"Nd"((uint16_t)0xcf9):"memory");
   for(;;)__asm__ volatile("cli;hlt");
  }
  log_text(" target=guest\n");
  uint64_t profile=SYLE_GUEST_BOOT_PROFILE;
#ifdef SYLE_M2_NESTED
  if(nested_enabled)profile=SYLE_GUEST_NESTED_BOOT_PROFILE;
#endif
  fmg_leave(&saved);
  win_warm_restart=true;
  result=fmg_release(ctx)||fmg_prepare(ctx,profile);
  win_warm_restart=false;
  return result;
 }
#endif
#ifdef SYLE_M2_RUNTIME_SMP
 if(!result&&firmware_bsp_halted&&!firmware_reported_halt){
  unsigned halted=1;
  for(unsigned i=0;i+1<FW_CPU_COUNT;i++){
   const struct firmware_ap_cpu *ap=&firmware_aps[i];
   if(ap->starts&&ap->last_reason==12&&!ap->initialized&&!ap->runnable&&!ap->halt_if)halted++;
  }
  if(halted==FW_CPU_COUNT){
   firmware_reported_halt=true;
   log_text("FMG.L1_HALTED cpus=");log_hex(halted);log_text("\n");
  }
 }
#endif
#ifdef SYLE_FIRMWARE_GRAPHICS
 if(!result&&!firmware_display_present(&mem,&fwcfg.graphics,active_apic.reference,false))result=fmg_failed_step(__LINE__);
#endif
#ifdef SYLE_BOOT_PERF
 if(!result)perf_poll();
#endif
 fmg.running=result==0;
 done:if(state.host_dirty||(changed&&!safe()))fatal();fmg_leave(&saved);return result;
}
static int fmg_stop(void*ctx){
 (void)ctx;struct mhc_saved saved=fmg_enter();int result=0;
 if(state.host_dirty||(changed&&!safe()))fatal();
 if(fmg.prepared&&!fmg.failed&&!fmg.paused){
#ifdef SYLE_BOOT_PERF
  if(!persistent_drain()){result=1;fmg.failed=true;goto done;}
#endif
#ifdef SYLE_M2_NESTED
  nested_drop_all(true);
#endif
  if(
#ifdef SYLE_FIRMWARE_GRAPHICS
   !firmware_display_present(&mem,&fwcfg.graphics,active_apic.reference,true)||
#endif
   !persistent_store.flush(persistent_store.ctx)||!fmg_snapshot(&fmg.stop_hash)){result=1;fmg.failed=true;goto done;}
  fmg.entries_at_stop=fmg_observed;fmg.paused=true;
  log_text("FMG.STOP generation=");log_hex(fmg.generation);log_text(" entries=");log_hex(fmg_observed);log_text(" state_hash=");log_hex(fmg.stop_hash);log_text(" running=0 retained=1\n");
 }
 fmg.running=false;
 done:fmg_leave(&saved);return result;
}
static int fmg_release(void*ctx){
 (void)ctx;struct mhc_saved saved=fmg_enter();int result=1;
 if(state.host_dirty||(changed&&!safe()))fatal();
 if(!fmg.owned){result=0;goto done;}
#ifdef SYLE_BOOT_PERF
 if(!persistent_drain())goto done;
#endif
 /* All operations are synchronous; no vCPU or producer is in flight. Disk
  * close failures retain ownership before any backing RAM can be released. */
#if defined(SYLE_M2_HOST_PARALLEL) && defined(SYLE_M2_WINDOWS)
 if(!win_warm_restart && pci_pt_active()){
  if(!pci_pt_quiesce_restart())goto done;
  pci_pt_shutdown();
 }
 if(!win_warm_restart)
#endif
 if(persistent_store.sectors&&!persistent_store_close())goto done;
#ifdef SYLE_M2_RUNTIME_SMP
 log_text("FMG.SMP_CLOCK scaled_ap_slots=");log_hex(firmware_smp.scaled_ap_slots);
 log_text(" idle_bsp_skips=");log_hex(firmware_smp.idle_bsp_skips);log_text("\n");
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
#ifdef SYLE_M2_NESTED
 nested_drop_all(false);
#endif
#ifdef SYLE_M2_DUAL_VCPU
#ifdef SYLE_M2_HOST_PARALLEL
 if(!fmp_release_vcpus())goto done;
 for(unsigned id=1;id<FMP_HOST_CPUS;id++)
  if(fmp_aps[id-1].backend.bound&&!fmp_call(id,FMP_CLOSE,0,0))goto done;

#else
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  uint64_t page=firmware_aps[id-1].page;
  if(page&&(!ops.vmclear(ops.context,page)||!release(0,page)))fatal();
 }
#endif
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
#ifdef SYLE_WINDOWS_EXIT_PROFILE
  if(firmware_aps[id-1].tpr_page&&!pmm_free_page(firmware_aps[id-1].tpr_page))goto done;
#endif
  firmware_aps[id-1]=(struct firmware_ap_cpu){0};
 }
 firmware_smp=(__typeof__(firmware_smp)){0};
 firmware_ap_id=1;
#endif
#ifdef SYLE_M2_FAST_REFERENCE
 uint64_t ref_reads=m2_hv_ref.fast_reads;
 if(!m2_hv_ref_stop())goto done;
#endif
 if(!lvh_close(&host))goto done;
#ifdef SYLE_M2_WINDOWS
#ifdef SYLE_WINDOWS_EXIT_PROFILE
#ifdef SYLE_M2_HOST_PARALLEL
 for(unsigned id=0;id<FW_CPU_COUNT;id++){
  if(win_lists[id].page&&!pmm_free_page(win_lists[id].page))goto done;
  win_lists[id].page=0;win_lists[id].active=NULL;
 }
#endif
#endif
 if(windows_irq.shadow_page){
  if(!pmm_free_page(windows_irq.shadow_page))goto done;
  windows_irq.shadow=NULL;windows_irq.shadow_page=0;
 }
#endif
 if(changed){if(!safe())fatal();__asm__ volatile("mov %0,%%cr4"::"r"(saved_cr4):"memory");changed=false;}
#ifdef SYLE_FIRMWARE_GRAPHICS
 struct fdp_stats display=firmware_display_stats();firmware_display_revoke();
 log_text("GFX.RELEASE generation=");log_hex(fmg.generation);log_text(" configs=");log_hex(fwcfg.graphics.configurations);log_text(" dma=");log_hex(fwcfg.graphics.transfers);log_text(" frames=");log_hex(display.frames);log_text(" pixels=");log_hex(display.pixels);log_text(" last_hash=");log_hex(display.last_hash);log_text(" scanout_revoked=");log_hex(!firmware_display_stats().active);log_text("\n");
#endif
 vfr_abort(&disk_ram);
#if defined(SYLE_M2_HOST_PARALLEL) && defined(SYLE_M2_WINDOWS)
 if(win_warm_restart){
  fmg.owned=fmg.prepared=fmg.running=fmg.paused=false;result=0;goto done;
 }
#endif
 if(!fwm_release(&mem))goto done;
 if(pmm_get_stats().allocated_pages!=fmg.baseline_pages){log_text("FMG.RELEASE page_balance_failed\n");goto done;}
#ifdef SYLE_M2_HOST_PARALLEL
 fmp_report();
#endif
 observation_deferred=false;observation_finished=true;console_sample_quiet=false;
#ifdef SYLE_M2_FAST_REFERENCE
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
 log_text("FMG.RELEASE generation=");log_hex(fmg.generation);log_text(" pages_baseline=");log_hex(fmg.baseline_pages);log_text(" pages_after=");log_hex(pmm_get_stats().allocated_pages);
 log_text(" vmx_active=");log_hex(host.active);log_text(" vmxon=");log_hex(host.vmxon_page);log_text(" vmcs=");log_hex(host.vmcs_page);log_text(" ept_released=");log_hex(!mem.prepared);log_text(" adapter_revoked=");log_hex(!disk_ram.active);
 log_text(" reads=");log_hex(disk_state.reads);log_text(" writes=");log_hex(disk_state.writes);log_text(" flushes=");log_hex(disk_state.flushes);log_text(" irq5=");log_hex(disk_irq5_receipts);
 log_text(" rx_sent=");log_hex(fmg.rx_sent);log_text(" rx_delivered=");log_hex(fmg.rx_delivered);log_text(" tx_produced=");log_hex(fmg.tx_produced);log_text(" tx_received=");log_hex(fmg.tx_received);
 log_text(" trace_failed=");log_hex(observation_trace.failed);log_text(" trace_dropped=");log_hex(observation_trace.dropped_bytes);log_text(" trace_encoded=");log_hex(observation_trace.encoded_bytes);log_text(" trace_summary_only1\n");
 fmg.owned=fmg.prepared=fmg.running=fmg.paused=false;result=0;
 done:fmg_leave(&saved);return result;
}
static int fmg_send(void*ctx,uint8_t b){(void)ctx;if(!fmg.prepared||fmg.failed)return -SYLE_GUEST_EBACKEND;if(fmg.rx_count==sizeof fmg.rx)return -SYLE_GUEST_EBUSY;fmg.rx[(fmg.rx_head+fmg.rx_count)%sizeof fmg.rx]=b;fmg.rx_count++;fmg.rx_sent++;return 0;}
static int fmg_recv(void*ctx){(void)ctx;if(!fmg.prepared)return -SYLE_GUEST_EBACKEND;if(!fmg.tx_count)return -SYLE_GUEST_EBUSY;uint8_t b=fmg.tx[fmg.tx_head];fmg.tx_head=(fmg.tx_head+1)%sizeof fmg.tx;fmg.tx_count--;fmg.tx_received++;return b;}
static int fmg_space(void*ctx){(void)ctx;return fmg.prepared&&!fmg.failed?(int)(sizeof fmg.rx-fmg.rx_count):-SYLE_GUEST_EBACKEND;}
static const struct guest_backend fmg_ops={fmg_prepare,fmg_start,fmg_stop,fmg_release,fmg_send,fmg_recv,fmg_space};
bool firmware_managed_install(void){if(fmg.installed||!disk_bytes||!ring3_guest_bind(&fmg_ops,0))return false;fmg.installed=true;log_text("FMG.BACKEND_INSTALLED fixed_UEFI_writable_disk_profile1\n");return true;}
