#include "../include/syle/boot.h"
#include "../include/syle/host_ap.h"
#include "../include/syle/host_smp_boot.h"

static unsigned fmp_owner(unsigned id){return id%host_pool.count;}
static const char *fmp_fail_reason="FIRMWARE MANAGEMENT HOST AP UNAVAILABLE";
const char *firmware_managed_host_error(void){return fmp_fail_reason;}
static uint32_t fmp_lapic_id(void){return host_apic_id(&host_pool.apic);}
static void fmp_lapic_eoi(void){host_apic_eoi(&host_pool.apic);}
static bool fmp_send_ipi(uint32_t target,uint32_t command){return host_apic_send(&host_pool.apic,target,command);}

static uint64_t fmp_tsc(void){
 uint32_t low,high;
 __asm__ volatile("lfence;rdtsc;lfence":"=a"(low),"=d"(high)::"memory");
 return ((uint64_t)high<<32)|low;
}
#ifdef SYLE_M2_WINDOWS
/* All intervals use one owner's TSC. AP execution overlaps BSP execution
 * and mailbox wait, so their totals are intentionally reported separately. */
static struct {
 _Alignas(64) uint64_t runs,prepare,guest,restore;
} win_round[FW_CPU_CAPACITY];
static struct {uint64_t calls,ticks;} win_wait[FMP_RUN+1];
#ifdef SYLE_TRACE_E1_CR8
#include "firmware_e1_trace.inc"
#endif
static enum lvs_result win_run_backend(void *context,struct lvs_state *s,const struct lvs_ops *o){
 unsigned id=(unsigned)(uintptr_t)context;
 struct lvn_context *cpu=o->ctx;
 uint64_t start=fmp_tsc();
#ifdef SYLE_TRACE_E1_CR8
 enum lvs_result result=id?win_switch_run(id,s,o):e1_run(s,o);
#else
 enum lvs_result result=win_switch_run(id,s,o);
#endif
 uint64_t end=fmp_tsc();
 if(result==LVS_EXIT&&cpu->entry_status==1&&start<=cpu->entry_tsc&&
    cpu->entry_tsc<=cpu->exit_tsc&&cpu->exit_tsc<=end){
  win_round[id].runs++;
  win_round[id].prepare+=cpu->entry_tsc-start;
  win_round[id].guest+=cpu->exit_tsc-cpu->entry_tsc;
  win_round[id].restore+=end-cpu->exit_tsc;
 }
 return result;
}
static enum lvs_result win_run(unsigned id,struct lvs_state *s,const struct lvs_ops *o){
 return firmware_run_cpu(id,fmp_owner(id),s,o,win_run_backend,(void*)(uintptr_t)id);
}
#define FMP_RUN_STATE(id,s,o) win_run(id,s,o)
#else
#define FMP_RUN_STATE(id,s,o) firmware_run_cpu(id,fmp_owner(id),s,o,0,0)
#endif
static bool fmp_acquire_ap(struct fmp_cpu *ap){
 uint64_t cr0,cr4,low,high;
 if(!firmware_cpu_reset_closed(&ap->session)||
    !lvb_bind_owned(&ap->session.backend,&memory_ops,&ap->session.ops,true)||
    ap->session.backend.apic_id!=ap->ap_id||!lvb_is_owner(&ap->session.backend)||
    !ap->session.ops.read_msr(ap->session.ops.context,0x488,&low)||
    !ap->session.ops.read_msr(ap->session.ops.context,0x489,&high))return false;
 __asm__ volatile("mov %%cr4,%0":"=r"(ap->session.control.cr4));
 cr4=ap->session.control.cr4|0x2000;
 if((cr4&low)!=low||(cr4&~high)||(ap->session.control.cr4&0x2000))return false;
 __asm__ volatile("mov %0,%%cr4"::"r"(cr4):"memory");
 ap->session.control.vmxe_changed=true;
 if(!lvh_open_cpu(&ap->session.host,&ap->session.ops))return false;
 __asm__ volatile("mov %%cr0,%0":"=r"(cr0));
 const struct lvp_caps *bsp=&host_pool.bsp.host.caps,*caps=&ap->session.host.caps;
 return cr0==ap->session.host.host.cr0&&ap->session.host.basic==host_pool.bsp.host.basic&&
        caps->pin==bsp->pin&&caps->primary==bsp->primary&&caps->secondary==bsp->secondary&&
        caps->entry==bsp->entry&&caps->exit==bsp->exit&&caps->ept==bsp->ept&&
        caps->cr0_fixed0==bsp->cr0_fixed0&&caps->cr0_fixed1==bsp->cr0_fixed1&&
        caps->cr4_fixed0==bsp->cr4_fixed0&&caps->cr4_fixed1==bsp->cr4_fixed1&&
        caps->physical_bits==bsp->physical_bits&&caps->timer_shift==bsp->timer_shift;
}
static bool fmp_open_ap(struct fmp_cpu *ap){
 if(!lvb_is_owner(&ap->session.backend))return false;
 return fwh_rebind_vmcs(&ap->session.host,&firmware_vm.memory,
                       host_ap_stack_top(ap->cpu),(uintptr_t)fallback);
}
/* Owning AP only, after its Guest/nested VMCS users have been joined and
 * cleared. Release the primary VMCS without VMXOFF or restoring CR4. */
static bool fmp_release_primary(struct fmp_cpu *ap){
 if(!ap->session.backend.bound||!lvb_is_owner(&ap->session.backend)||
    !ap->session.host.cpu.active)return false;
 return lvh_release_vmcs(&ap->session.host);
}
static bool fmp_close_ap(struct fmp_cpu *ap){
 if(ap->session.backend.bound){
  if(!lvb_is_owner(&ap->session.backend))return false;
  if(ap->session.host.cpu.active&&!fmp_release_primary(ap))return false;
  if(!lvh_close(&ap->session.host))return false;
 }
 if(ap->session.control.vmxe_changed){
  uint64_t cr4;
  __asm__ volatile("mov %1,%%cr4;mov %%cr4,%0":"=r"(cr4):"r"(ap->session.control.cr4):"memory");
  if(cr4!=ap->session.control.cr4)return false;
  ap->session.control.vmxe_changed=false;
 }
 if(!firmware_cpu_reset_closed(&ap->session))return false;
#ifdef SYLE_M2_RUNTIME_PARALLEL
 ap->entry_write_count=0;
#endif
 return true;
}
#if defined(SYLE_M2_RUNTIME_PARALLEL) && defined(SYLE_M2_NESTED)
/* A physical owner can finish register-only KVM accesses without a
 * round trip to the device coordinator. The VMCS12 and register bank
 * belong exclusively to this vCPU until the group is joined. */
static bool fmp_nested_register_burst(struct fmp_cpu *ap,struct firmware_ap_cpu *vcpu,unsigned id){
 struct nested_l1_context *ctx=&firmware_vm.nested[id];
 for(unsigned burst=0;burst<32&&vcpu->execution.native.entry_status==1;burst++){
  if(!firmware_vcpu_events_idle(&vcpu->execution))return false;
  uint64_t reason,info,flags,rip,len,cs,ar,base,block,vector,event;
  if(!lvb_read(&ap->session.backend,0x4402,&reason))return false;
  if(reason!=23&&reason!=25)break;
  if(!lvb_read(&ap->session.backend,0x440e,&info)||!lvb_read(&ap->session.backend,0x6820,&flags))return false;
  unsigned data=(info>>3)&15,field=(info>>28)&15;
  if(!(info&(1u<<10))||(flags&(512|256))||field==4||data==4)break;
  if(!lvb_read(&ap->session.backend,0x0802,&cs)||!lvb_read(&ap->session.backend,0x4816,&ar)||
     !lvb_read(&ap->session.backend,0x6808,&base)||!lvb_read(&ap->session.backend,0x4824,&block)||
     !lvb_read(&ap->session.backend,0x4408,&vector)||!lvb_read(&ap->session.backend,0x4016,&event)||
     !lvb_read(&ap->session.backend,0x440c,&len)||!lvb_read(&ap->session.backend,0x681e,&rip))return false;
  if((cs&3)||(ar&~UINT64_C(1))!=0xa09a||base||block||(vector>>31)||event||
     (len!=3&&len!=4)||rip>UINT64_MAX-len||((rip+len)>>47!=0&&(rip+len)>>47!=0x1ffff))break;
  struct nvmx_request request={.op=reason==23?NVMX_READ:NVMX_WRITE,.flags=flags};
  if(!vcpu_reg_read(vcpu->execution.native.gpr,field,&request.field)||
     !vcpu_reg_read(vcpu->execution.native.gpr,data,&request.value))return false;
  struct nvmx_result result=nvmx_execute(&ctx->vmcs,request);
  if(result.status!=NVMX_SUCCESS&&result.status!=NVMX_FAIL_VALID&&result.status!=NVMX_FAIL_INVALID)
   return false;
  if(result.status==NVMX_SUCCESS&&reason==23&&!vcpu_reg_write(vcpu->execution.native.gpr,data,result.value))return false;
  if(!ap->session.ops.vmwrite(&ap->session.backend,0x6820,result.flags)||
     !ap->session.ops.vmwrite(&ap->session.backend,0x681e,rip+len))return false;
  ctx->last_field=request.field;
  ctx->irq0_cost.vmx_ops++;
  vcpu->entries++;ap->entries++;
  vcpu->execution.native.resume=1;
  if(!fwm_cpp_can_enter(&firmware_vm.memory)||!lvn_enter(&vcpu->execution.native))return false;
 }
 return true;
}

/* Called with this guest's FX/MSR bank installed and host IRQs disabled.
 * Finish the state capture and host restore even after a later entry fails. */
static bool fmp_nested_enter(void *native_context){
 struct firmware_ap_cpu *vcpu=(void*)((char*)native_context-
                                      offsetof(struct firmware_ap_cpu,execution.native));
 unsigned id=(unsigned)(vcpu-firmware_vm.aps)+1;
 struct fmp_cpu *ap=&host_pool.aps[fmp_owner(id)-1];
 if(!fwm_cpp_can_enter(&firmware_vm.memory)||!lvn_enter(native_context))return false;
 ap->register_burst_ok=fmp_nested_register_burst(ap,vcpu,id);
 return true;
}
#endif
static bool fmp_run_ap(struct fmp_cpu *ap){
 if(!ap->session.host.ready||!ap->session.backend.current)return false;

 if(!ap->b||ap->b>=FW_CPU_COUNT||fmp_owner(ap->b)!=ap->id||
    (ap->session.backend.current!=firmware_vm.aps[ap->b-1].page
#ifdef SYLE_M2_NESTED
     &&(!firmware_vm.nested_enabled||ap->session.backend.current!=firmware_vm.nested[ap->b].cpu.page)
#endif
    ))return false;
 unsigned id=(unsigned)ap->b;
 struct firmware_ap_cpu *vcpu=&firmware_vm.aps[id-1];
#ifdef SYLE_M2_RUNTIME_PARALLEL
 for(unsigned i=0;i<ap->entry_write_count;i++)
  if(!ap->session.ops.vmwrite(ap->session.ops.context,ap->entry_writes[i].field,ap->entry_writes[i].value))return false;
 ap->entry_write_count=0;
#endif
#if defined(SYLE_M2_RUNTIME_PARALLEL) && defined(SYLE_M2_NESTED)
 if(ap->a!=1&&firmware_vm.nested_enabled&&ap->session.backend.current==vcpu->page&&firmware_vcpu_events_idle(&vcpu->execution)&&
    vcpu->execution.mode.ia32e&&(vcpu->execution.mode.cr4&0x2000)&&firmware_vm.nested[id].vmcs.active){
  struct lvs_ops batch_ops=vcpu->execution.state_ops;
  batch_ops.enter=fmp_nested_enter;
  ap->register_burst_ok=true;
  ap->run=FMP_RUN_STATE(id,&vcpu->execution.state,&batch_ops);
  if(!ap->register_burst_ok)return false;
 }else
#endif
 ap->run=FMP_RUN_STATE(id,&vcpu->execution.state,&vcpu->execution.state_ops);
 ap->run_reason=UINT64_MAX;
#ifdef FMP_EXIT_SNAPSHOT
 vcpu->exit_cached=0;
 if(ap->run==LVS_EXIT&&vcpu->execution.native.entry_status==1){
  if(!lvb_read(&ap->session.backend,0x4402,&ap->run_reason))return false;
  vcpu->exit_fields[0]=ap->run_reason;
  unsigned count=FMP_COMMON_EXIT_FIELDS;
  switch(ap->run_reason){
  case 14:case 29:case 30:case 31:case 32:case 40:case 48:
   count=sizeof fmp_exit_fields/sizeof fmp_exit_fields[0];
   break;
  }
  if(ap->session.backend.current!=vcpu->page)count=0;
  for(unsigned i=1;i<count;i++)
   if(!lvb_read(&ap->session.backend,fmp_exit_fields[i],&vcpu->exit_fields[i]))return false;
  vcpu->exit_cached=count;
 }
#else
 if(ap->a&&ap->run==LVS_EXIT&&!lvb_read(&ap->session.backend,0x4402,&ap->run_reason))return false;
#endif
 uint64_t cr0,cr3,cr4;
 __asm__ volatile("mov %%cr0,%0":"=r"(cr0));
 __asm__ volatile("mov %%cr3,%0":"=r"(cr3));
 __asm__ volatile("mov %%cr4,%0":"=r"(cr4));
 return !vcpu->execution.state.host_dirty&&cr0==ap->session.host.host.cr0&&
        cr3==ap->session.host.host.cr3&&cr4==ap->session.host.host.cr4;
}
static bool fmp_dispatch(struct fmp_cpu *ap){
 switch(ap->op){
#ifdef SYLE_M2_NESTED
 case FMP_READ_BATCH: case FMP_WRITE_BATCH: {
  struct nested_vmcs_batch *batch=(void*)(uintptr_t)ap->a;
  if(batch->count>LVP_MAX_FIELDS)return false;
  for(unsigned i=0;i<batch->count;i++){
   uint32_t f=batch->entry[i].field;
   if(ap->op==FMP_WRITE_BATCH?!ap->session.ops.vmwrite(ap->session.ops.context,f,batch->entry[i].value):
                              !lvb_read(&ap->session.backend,f,&batch->entry[i].value))return false;
  }
  return true;
 }
#endif
 case FMP_BIND_VCPU: {
  if(!ap->a||ap->a>=FW_CPU_COUNT||fmp_owner(ap->a)!=ap->id)return false;
  struct firmware_ap_cpu *vcpu=&firmware_vm.aps[ap->a-1];
  if(vcpu->page!=ap->b||!ap->session.ops.vmclear(ap->session.ops.context,vcpu->page)||
     !lvb_switch_current(&ap->session.backend,ap->session.backend.current,vcpu->page))return false;
  return lvn_bind_ap(&vcpu->execution.native,&vcpu->execution.state_ops)&&
         fwh_program_reset(&ap->session.host,host_ap_stack_top(ap->cpu),(uintptr_t)fallback);
 }
 case FMP_ACQUIRE:return fmp_acquire_ap(ap);
 case FMP_OPEN:return fmp_open_ap(ap);
 case FMP_CLOSE:return fmp_close_ap(ap);
 case FMP_RELEASE_VMCS:return fmp_release_primary(ap);
 case FMP_READ:return lvb_read(&ap->session.backend,ap->a,&ap->value);
 case FMP_WRITE:return ap->session.ops.vmwrite(ap->session.ops.context,ap->a,ap->b);
 case FMP_SWITCH:return lvb_switch_current(&ap->session.backend,ap->a,ap->b);
 case FMP_CLEAR:return ap->session.ops.vmclear(ap->session.ops.context,ap->a);
 case FMP_SHOOTDOWN:
  if(!lvb_is_owner(&ap->session.backend))return false;
  /* fall through */
 case FMP_INVEPT:return ap->session.ops.invept(ap->session.ops.context,ap->a);
 case FMP_RESET:
  return fwh_program_reset(&ap->session.host,host_ap_stack_top(ap->cpu),
                                         (uintptr_t)fallback);
 case FMP_TSC:ap->value=fmp_tsc();return true;
 case FMP_RUN:return fmp_run_ap(ap);
 }
 return false;
}
static void fmp_interrupt(void *context){
 struct fmp_cpu *ap=context;
 fmp_lapic_eoi();
 ap->host_ipis++;
}
static __attribute__((noreturn)) void fmp_ap(void *context){
 struct fmp_cpu *ap=context;
 host_ap_set_ipi(fmp_interrupt,ap);
 host_ap_publish_online(ap->cpu);
 uint64_t last=0;
 for(;;){
  uint64_t request=__atomic_load_n(&ap->request,__ATOMIC_ACQUIRE);
  if(request==last){
   if(ap->session.host.cpu.active)__asm__ volatile("pause");
   else __asm__ volatile("sti;hlt;cli":::"memory");
   continue;
  }
  /* Consume the hardware IPI before acknowledging its command. All
   * other AP root and VM-entry paths keep host interrupts disabled. */
  if(ap->waking||ap->op==FMP_SHOOTDOWN){
   while(ap->host_ipis==ap->previous_ipis)
    __asm__ volatile("sti;hlt;cli":::"memory");
   if(ap->host_ipis!=ap->previous_ipis+1)break;
  }
  ap->ok=fmp_dispatch(ap);
  last=request;
  __atomic_store_n(&ap->done,last,__ATOMIC_RELEASE);
 }
 for(;;)__asm__ volatile("cli;hlt");
}
static bool fmp_faulted(struct fmp_cpu *ap){
 struct host_ap_fault fault;
 if(!host_ap_read_fault(ap->cpu,&fault))return false;
 log_text("FMG.HOST_AP_FAULT vector=");log_hex(fault.vector);
 log_text(" error=");log_hex(fault.error);
 log_text(" rip=");log_hex(fault.rip);
 log_text(" operation=");log_hex(ap->op);log_text("\n");
 return true;
}
bool firmware_managed_host_start(const struct syle_boot_info *boot){
 perf_early_mark("host_cpu_start");
 uint32_t a,b,c,d;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1),"c"(0));
 if(!(c&(1u<<5))||!(d&(1u<<9)))return false;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000000),"c"(0));
 if(a<0x80000001)return false;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000001),"c"(0));
 if((d&0x20100000)!=0x20100000)return false;
 struct host_cpu_topology top;
 enum host_topology_result topology=host_smp_discover(boot,&top);
 if(topology==HOST_TOPOLOGY_APIC_MODE){
  fmp_fail_reason="HOST AP FAIL: APIC_MODE";
  log_text("FMG.HOST_APIC_MODE apic_base=");log_hex(host_apic_base());log_text("\n");return false;
 }
 if(topology!=HOST_TOPOLOGY_OK){
  fmp_fail_reason="HOST AP FAIL: ACPI_MADT_TOPOLOGY";
  log_text("FMG.HOST_APIC_TOPOLOGY_UNAVAILABLE\n");return false;
 }
 host_pool.apic.x2apic=top.x2apic;
 host_pool.bsp_id=top.bsp_id;
 host_pool.apic.registers=(void*)(uintptr_t)top.lapic_base;
#ifdef SYLE_M2_WINDOWS
 win_restart_host=boot->restart_host==1;
#endif
 host_pool.count=top.enabled_count>1+HOST_AP_LIMIT?1+HOST_AP_LIMIT:top.enabled_count;
 if(boot->host_cpus && boot->host_cpus<host_pool.count)host_pool.count=boot->host_cpus;
 log_text("FMG.HOST_CPU_COUNT available=");log_hex(top.enabled_count);
 log_text(" requested=");log_hex(boot->host_cpus);
 log_text(" selected=");log_hex(host_pool.count);log_text("\n");
 if(host_pool.count==1){
  if(!host_pool.apic.x2apic)host_pool.apic.registers=paging_map_mmio(top.lapic_base,4096);
  return host_pool.apic.x2apic||host_pool.apic.registers;
 }
 if(!host_smp_trampoline_owned(boot)){
  fmp_fail_reason="HOST AP FAIL: TRAMPOLINE_RANGE";
  log_text("FMG.HOST_TRAMPOLINE_UNAVAILABLE base=");log_hex(boot->ap_trampoline.base);log_text("\n");return false;
 }
 void *contexts[HOST_AP_LIMIT];
 struct host_ap *handles[HOST_AP_LIMIT];
 for(unsigned id=1;id<FMP_HOST_CPUS;id++){
  struct fmp_cpu *ap=&host_pool.aps[id-1];
  ap->id=id;
  ap->ap_id=top.ap_ids[id-1];
  contexts[id-1]=ap;
 }
 if(!host_ap_prepare(boot,&top,fmp_ap,contexts,FMP_HOST_CPUS-1,handles)||
    fmp_lapic_id()!=host_pool.bsp_id){
  fmp_fail_reason="HOST AP FAIL: TRAMPOLINE_SETUP";
  log_text("FMG.HOST_TRAMPOLINE_SETUP_FAILED\n");return false;
 }
 for(unsigned id=1;id<FMP_HOST_CPUS;id++)host_pool.aps[id-1].cpu=handles[id-1];
 log_text("[1/6] SMP: Starting host AP cores...\n");
 for(unsigned id=1;id<FMP_HOST_CPUS;id++){
  struct fmp_cpu *ap=&host_pool.aps[id-1];
  enum host_ap_start_result started=host_ap_start(ap->cpu,&host_pool.apic);
  if(started==HOST_AP_START_SEND||started==HOST_AP_START_INVALID){
   fmp_fail_reason="HOST AP FAIL: INIT_SIPI_SEND";
   log_text("FMG.HOST_START_IPI_FAILED ap=");log_hex(ap->ap_id);log_text("\n");return false;
  }
  if(started!=HOST_AP_STARTED){
   (void)fmp_faulted(ap);
   fmp_fail_reason="HOST AP FAIL: AP_NOT_ONLINE";
   log_text("FMG.HOST_AP_NOT_ONLINE ap=");log_hex(ap->ap_id);log_text("\n");return false;
  }
  log_text("FMG.HOST_CPUS bsp=");log_hex(host_pool.bsp_id);log_text(" ap=");log_hex(ap->ap_id);
  log_text(" l1_cpu=");log_hex(id);log_text("\n");
 }
 perf_early_mark("host_cpus_online");
 log_text("[1/6] SMP: All host cores online\n");
 return true;
}
static bool fmp_idle(const struct fmp_cpu *ap){
 return __atomic_load_n(&ap->done,__ATOMIC_ACQUIRE)==ap->request;
}
/* BSP is the only producer. Every in-flight command must acknowledge before
 * the coordinator updates shared devices, guest RAM, or EPT. */
static void fmp_submit(struct fmp_cpu *ap,enum fmp_operation op,uint64_t a,uint64_t b){
 if(!fmp_idle(ap)||ap->request==UINT64_MAX||fmp_faulted(ap))fatal();
 ap->op=op;ap->a=a;ap->b=b;
 ap->waking=!ap->session.host.cpu.active;
 bool interrupt=ap->waking||op==FMP_SHOOTDOWN;
 if(interrupt)ap->previous_ipis=ap->host_ipis;
 __atomic_store_n(&ap->request,ap->request+1,__ATOMIC_RELEASE);
 if(interrupt&&!fmp_send_ipi(ap->ap_id,0x40))fatal();
}
static bool fmp_wait(struct fmp_cpu *ap){
#ifdef SYLE_M2_WINDOWS
 uint64_t start=fmp_tsc();
#endif
 for(uint64_t i=0;i<UINT64_C(100000000);i++){
  if(fmp_idle(ap)){
#ifdef SYLE_M2_WINDOWS
   uint64_t ticks=fmp_tsc()-start;
   win_wait[ap->op].calls++;win_wait[ap->op].ticks+=ticks;
#endif
   return ap->ok;
  }
  if(fmp_faulted(ap))fatal();
  __asm__ volatile("pause");
 }
 log_text("FMG.HOST_AP_TIMEOUT resources_retained cpu=");log_hex(ap->id);log_text("\n");
 fatal();
}
static bool fmp_call(unsigned id,enum fmp_operation op,uint64_t a,uint64_t b){
 if(!id||id>=FMP_HOST_CPUS)return false;
 struct fmp_cpu *ap=&host_pool.aps[id-1];
 fmp_submit(ap,op,a,b);
 return fmp_wait(ap);
}
/* Bound cross-core timestamp skew by the shortest measured round trip. */
static void fmp_calibrate_tsc(unsigned id){
 struct fmp_cpu *ap=&host_pool.aps[id-1];
 ap->tsc_uncertainty=UINT64_MAX;
 for(unsigned i=0;i<16;i++){
  const uint64_t before=fmp_tsc();
  if(!fmp_call(id,FMP_TSC,0,0))fatal();
  const uint64_t after=fmp_tsc();
  if(before<=ap->value&&ap->value<=after&&after-before<ap->tsc_uncertainty)
   ap->tsc_uncertainty=after-before;
 }
}
static void fmp_report(void){
 for(unsigned id=1;id<FMP_HOST_CPUS;id++){
  struct fmp_cpu *ap=&host_pool.aps[id-1];
  log_text("FMG.HOST_PARALLEL ap_entries=");log_hex(ap->entries);
  log_text(" l1_cpu=");log_hex(id);
  log_text(" l1_overlap_pairs=");log_hex(ap->l1_pairs);
  log_text(" l2_overlap_pairs=");log_hex(ap->nested_pairs);
  log_text(" l2_overlap_tsc=");log_hex(ap->overlap_ticks);
  log_text(" host_tsc_uncertainty=");log_hex(ap->tsc_uncertainty);
  log_text(" cross_ipis=");log_hex(host_pool.cross_ipis);
  log_text(" shared_ept_ack=");log_hex(ap->shootdowns);
  log_text(" host_ipi_ack=");log_hex(ap->host_ipis);
  log_text(" bsp_l2_invept=");log_hex(host_pool.bsp_flushes);
  log_text(" ap_l2_invept=");log_hex(ap->nested_flushes);
  log_text(" all_l1_overlap_groups=");log_hex(host_pool.all_l1_overlaps);
  log_text(" all_l2_overlap_groups=");log_hex(host_pool.all_nested_overlaps);
  log_text(" ap_vmx_active=");log_hex(ap->session.host.cpu.active);
  log_text(" ap_vmxon=");log_hex(ap->session.host.cpu.page);
  log_text(" ap_vmcs=");log_hex(ap->session.host.vmcs.page);log_text("\n");
  ap->entries=ap->l1_pairs=ap->nested_pairs=ap->overlap_ticks=ap->shootdowns=ap->nested_flushes=0;
 }
 host_pool.cross_ipis=host_pool.bsp_flushes=host_pool.all_l1_overlaps=host_pool.all_nested_overlaps=0;
}

static bool fmp_quiescent(void){
 if(host_pool.selected||host_pool.bsp_id!=fmp_lapic_id())return false;
 for(unsigned i=0;i<FMP_HOST_CPUS-1;i++){
  struct fmp_cpu *ap=&host_pool.aps[i];
  if(!fmp_idle(ap)||!host_ap_online(ap->cpu)||fmp_faulted(ap))return false;
 }
 return true;
}
#ifdef FMP_EXIT_SNAPSHOT
static uint64_t *fmp_cached_field(uint32_t field){
 struct firmware_ap_cpu *vcpu=&firmware_vm.aps[host_pool.selected-1];
 if(host_pool.aps[fmp_owner(host_pool.selected)-1].session.backend.current!=vcpu->page)return NULL;
 for(unsigned i=0;i<vcpu->exit_cached;i++)
  if(fmp_exit_fields[i]==field)return &vcpu->exit_fields[i];
 return NULL;
}
static bool fmp_read(uint32_t field,uint64_t *value){
 unsigned owner=fmp_owner(host_pool.selected);
 if(!owner)return lvb_read(&host_pool.bsp.backend,field,value);
 const uint64_t *cached=fmp_cached_field(field);
 if(cached){*value=*cached;return true;}
 if(!fmp_call(owner,FMP_READ,field,0))return false;
 *value=host_pool.aps[owner-1].value;
 return true;
}
static bool fmp_write(uint32_t field,uint64_t value){
 unsigned owner=fmp_owner(host_pool.selected);
 if(!owner)return host_pool.bsp.ops.vmwrite(host_pool.bsp.ops.context,field,value);
#ifdef SYLE_M2_RUNTIME_PARALLEL
 if(host_pool.stage_entry){
  struct fmp_cpu *ap=&host_pool.aps[owner-1];
  unsigned i=ap->entry_write_count;
  if(i==sizeof ap->entry_writes/sizeof ap->entry_writes[0])return false;
  ap->entry_writes[i].field=field;
  ap->entry_writes[i].value=value;
  ap->entry_write_count++;
 }else
#endif
 if(!fmp_call(owner,FMP_WRITE,field,value))return false;
 uint64_t *cached=fmp_cached_field(field);
 if(cached)*cached=value;
 return true;
}
#endif
static bool fmp_switch(uint64_t from,uint64_t to){
#ifdef SYLE_M2_NESTED
 if(firmware_vm.nested_enabled&&firmware_vm.nested_current->cpu.page&&
    (from==firmware_vm.nested_current->cpu.page||to==firmware_vm.nested_current->cpu.page)){
  unsigned id=firmware_vm.nested_current-firmware_vm.nested,owner=fmp_owner(id);
  if(host_pool.selected!=id)return false;
  if(id)firmware_vm.aps[id-1].exit_cached=0;
  return owner?fmp_call(owner,FMP_SWITCH,from,to):lvb_switch_current(&host_pool.bsp.backend,from,to);
 }
#endif
 if(host_pool.selected){
  unsigned owner=fmp_owner(host_pool.selected);
  if(from!=firmware_vm.aps[host_pool.selected-1].page||to!=host_pool.bsp.host.vmcs.page)return false;
  if(owner){
   if(host_pool.aps[owner-1].session.backend.current!=from||host_pool.bsp.backend.current!=to)return false;
  }else if(!lvb_switch_current(&host_pool.bsp.backend,from,to))return false;
  host_pool.selected=0;
  return true;
 }
 if(from!=host_pool.bsp.host.vmcs.page||host_pool.bsp.backend.current!=from||!firmware_vm.selected_ap||
    firmware_vm.selected_ap>=FW_CPU_COUNT||to!=firmware_ap.page)return false;
 unsigned owner=fmp_owner(firmware_vm.selected_ap);
 if(owner){
  uint64_t current=host_pool.aps[owner-1].session.backend.current;
  if(current!=to&&!fmp_call(owner,FMP_SWITCH,current,to))return false;
 }else if(!lvb_switch_current(&host_pool.bsp.backend,from,to))return false;
 host_pool.selected=firmware_vm.selected_ap;
 return true;
}
static bool fmp_reset_vcpu(unsigned id){
 unsigned owner=fmp_owner(id);
 firmware_vm.aps[id-1].exit_cached=0;
 return owner?fmp_call(owner,FMP_RESET,0,0):
              fwh_program_reset(&host_pool.bsp.host,(uintptr_t)(fallback_stack+sizeof fallback_stack),(uintptr_t)fallback);
}
static bool fmp_shared_invept(void){
 for(unsigned i=0;i<FMP_HOST_CPUS-1;i++)
  if(!fmp_idle(&host_pool.aps[i]))return false;
 if(host_pool.bsp.host.cpu.active&&!host_pool.bsp.ops.invept(host_pool.bsp.ops.context,firmware_vm.memory.eptp))return false;
 for(unsigned i=0;i<FMP_HOST_CPUS-1;i++)
  if(host_pool.aps[i].session.host.cpu.active)fmp_submit(&host_pool.aps[i],FMP_SHOOTDOWN,firmware_vm.memory.eptp,0);
 bool ok=true;
 for(unsigned i=0;i<FMP_HOST_CPUS-1;i++){
  struct fmp_cpu *ap=&host_pool.aps[i];
  if(!ap->session.host.cpu.active)continue;
  if(fmp_wait(ap))ap->shootdowns++;
  else ok=false;
 }
 return ok;
}
static enum lvs_result fmp_run_remote(void){
 unsigned owner=fmp_owner(host_pool.selected);
 if(!owner)return FMP_RUN_STATE(host_pool.selected,&firmware_ap.execution.state,&firmware_ap.execution.state_ops);
 if(!fmp_call(owner,FMP_RUN,0,host_pool.selected))fatal();
 struct fmp_cpu *ap=&host_pool.aps[owner-1];
 if(ap->run==LVS_EXIT)ap->entries++;
 return ap->run;
}

static uint64_t fmp_overlap(const struct lvn_context *local,const struct lvn_context *remote,
                            uint64_t uncertainty){
 uint64_t begin=local->entry_tsc>remote->entry_tsc?local->entry_tsc:remote->entry_tsc;
 uint64_t end=local->exit_tsc<remote->exit_tsc?local->exit_tsc:remote->exit_tsc;
 if(end<=begin||end-begin<=8192||end-begin-8192<=uncertainty)return 0;
 return end-begin;
}
#ifndef SYLE_M2_RUNTIME_PARALLEL
typedef __uint128_t fmp_cpu_mask;
static inline fmp_cpu_mask fmp_cpu_bit(unsigned id){return (fmp_cpu_mask)1<<id;}
static void fmp_count_overlap(fmp_cpu_mask mask,bool nested){
 uint64_t begin=firmware_vm.bsp.native.entry_tsc,end=firmware_vm.bsp.native.exit_tsc,uncertainty=0;
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  if(!(mask&(fmp_cpu_bit(id))))continue;
  struct fmp_cpu *ap=&host_pool.aps[id-1];
  const struct lvn_context *remote=&firmware_vm.aps[id-1].execution.native;
  uint64_t overlap=fmp_overlap(&firmware_vm.bsp.native,remote,ap->tsc_uncertainty);
  if(overlap){
   if(nested){ap->nested_pairs++;ap->overlap_ticks+=overlap;}
   else ap->l1_pairs++;
  }
  if(remote->entry_tsc>begin)begin=remote->entry_tsc;
  if(remote->exit_tsc<end)end=remote->exit_tsc;
  if(ap->tsc_uncertainty>uncertainty)uncertainty=ap->tsc_uncertainty;
 }
 /* Both ends of the common interval can come from remote clocks. */
 if(mask==(~(fmp_cpu_mask)0>>(128-FW_CPU_COUNT))&&end>begin&&end-begin>8192&&
    (end-begin-8192)/2>uncertainty){
  if(nested)host_pool.all_nested_overlaps++;
  else host_pool.all_l1_overlaps++;
 }
}
static void fmp_l1_group_run(fmp_cpu_mask mask,enum lvs_result *bsp_result){
 for(unsigned id=1;id<FW_CPU_COUNT;id++)
  if(mask&(fmp_cpu_bit(id)))fmp_submit(&host_pool.aps[id-1],FMP_RUN,1,id);
 if(bsp_result)*bsp_result=FMP_RUN_STATE(0,&firmware_vm.bsp.state,&firmware_vm.bsp.state_ops);
 fmp_cpu_mask entered=1;
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  if(!(mask&(fmp_cpu_bit(id))))continue;
  struct fmp_cpu *ap=&host_pool.aps[id-1];
  if(!fmp_wait(ap))fatal();
  if(ap->run==LVS_EXIT){
   ap->entries++;
   if(!(ap->run_reason>>16))entered|=fmp_cpu_bit(id);
  }
 }
 if(!safe())fatal();
 uint64_t reason;
 if(bsp_result&&*bsp_result==LVS_EXIT&&lvb_read(&host_pool.bsp.backend,0x4402,&reason)&&!(reason>>16))
  fmp_count_overlap(entered,false);
}

#endif /* fixed one-to-one host profile */

#ifdef SYLE_M2_NESTED
static bool fmp_vmcs_batch(struct nested_vmcs_batch *batch,bool write){
 return fmp_call(fmp_owner(host_pool.selected),write?FMP_WRITE_BATCH:FMP_READ_BATCH,(uintptr_t)batch,0);
}
static bool fmp_nested_invept(unsigned id,uint64_t eptp){
 id=fmp_owner(id);
 if(id){
  if(!fmp_call(id,FMP_INVEPT,eptp,0))return false;
  host_pool.aps[id-1].nested_flushes++;
 }else{
  if(!host_pool.bsp.ops.invept(host_pool.bsp.ops.context,eptp))return false;
  host_pool.bsp_flushes++;
 }
 return true;
}
#ifndef SYLE_M2_RUNTIME_PARALLEL
static bool fmp_owner_switch(unsigned id,uint64_t from,uint64_t to){
 return id?fmp_call(id,FMP_SWITCH,from,to):lvb_switch_current(&host_pool.bsp.backend,from,to);
}

#if defined(SYLE_M2_WINDOWS) && defined(SYLE_M2_NESTED)
static bool nested_win_has_event(unsigned id);
#endif
/* Prepare suspended peers without changing the coordinator's current owner.
 * Each submitted VM-entry finishes before any of these exits is emulated.
 * A prefetched exit is consumed once, in that vCPU's normal dispatch slot. */
static enum lvs_result fmp_nested_run(struct nested_l1_context *local,bool pair){
 const unsigned owner=local-firmware_vm.nested;
 if(!pair||host_pool.count<FW_CPU_COUNT)return owner?fmp_run_remote():FMP_RUN_STATE(0,&firmware_vm.bsp.state,&firmware_vm.bsp.state_ops);
 bool run[NESTED_L1_CPUS]={0};
 fmp_cpu_mask entered=0;
 uint32_t resume[NESTED_L1_CPUS];
 enum lvs_result outcomes[NESTED_L1_CPUS];
 run[owner]=true;
 for(unsigned id=0;id<FW_CPU_COUNT;id++){
  struct nested_l1_context *peer=&firmware_vm.nested[id];
  if(id==owner||!peer->entry.suspended||peer->entry.halted||peer->entry.prefetched)continue;
#ifdef SYLE_M2_WINDOWS
  if(nested_win_has_event(id))continue;
#endif
#ifdef SYLE_M2_L2_TSC_SCALING
  if(peer->entry.tsc_sequence&&!m2_hv_ref_sequence_valid(peer->entry.tsc_sequence))continue;
#endif
  uint64_t ticks;
  if(!nested_preempt_ticks(peer,&ticks))fatal();
  if(!fmp_owner_switch(id,*peer->l1_page,peer->cpu.page))fatal();
  if(!(id?fmp_call(id,FMP_WRITE,0x482e,ticks):host_pool.bsp.ops.vmwrite(host_pool.bsp.ops.context,0x482e,ticks)))fatal();
  resume[id]=peer->l1_native->resume;
  peer->l1_native->resume=peer->cpu.launched;
  run[id]=true;
 }
 for(unsigned id=1;id<FW_CPU_COUNT;id++)
  if(run[id])fmp_submit(&host_pool.aps[id-1],FMP_RUN,1,id);
 if(run[0])outcomes[0]=FMP_RUN_STATE(0,&firmware_vm.bsp.state,&firmware_vm.bsp.state_ops);
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  if(!run[id])continue;
  struct fmp_cpu *ap=&host_pool.aps[id-1];
  if(!fmp_wait(ap))fatal();
  outcomes[id]=ap->run;
  if(ap->run==LVS_EXIT)ap->entries++;
  if(ap->run==LVS_EXIT&&!(ap->run_reason>>16))entered|=fmp_cpu_bit(id);
 }
 if(!safe())fatal();
 uint64_t reason;
 if(run[0]&&outcomes[0]==LVS_EXIT&&lvb_read(&host_pool.bsp.backend,0x4402,&reason)&&!(reason>>16))
  fmp_count_overlap(entered|1u,true);
 for(unsigned id=0;id<FW_CPU_COUNT;id++){
  if(!run[id]||id==owner)continue;
  struct nested_l1_context *peer=&firmware_vm.nested[id];
  peer->l1_native->resume=resume[id];
  peer->entry.outcome=outcomes[id];
  peer->entry.prefetched=true;
  if(!fmp_owner_switch(id,peer->cpu.page,*peer->l1_page))fatal();
 }
 return outcomes[owner];
}
#else
#include "../hvpp/hv/vmx/nested/vmx_nested_parallel.h"
static unsigned fmp_np_owner(void *c,unsigned id){(void)c;return fmp_owner(id);}
static bool fmp_np_eligible(void *c,unsigned id){
 (void)c;
 struct nested_l1_context *peer=&firmware_vm.nested[id];
 if(!peer->entry.suspended||peer->entry.halted||peer->entry.prefetched||(id&&peer->pause_backoff))return false;
#ifdef SYLE_M2_L2_TSC_SCALING
 if(peer->entry.tsc_sequence&&!m2_hv_ref_sequence_valid(peer->entry.tsc_sequence))return false;
#endif
 return true;
}
static bool fmp_np_prepare(void *c,unsigned owner,unsigned id,uint64_t *prev_page,unsigned *prev_resume){
 (void)c;
 struct nested_l1_context *peer=&firmware_vm.nested[id];
 uint64_t ticks=0;
 if(!nested_preempt_ticks(peer,&ticks))fatal();
 uint64_t current=owner?host_pool.aps[owner-1].session.backend.current:host_pool.bsp.backend.current;
 if(owner){
  if(!fmp_call(owner,FMP_SWITCH,current,peer->cpu.page)||!fmp_call(owner,FMP_WRITE,0x482e,ticks))fatal();
 }else if(!lvb_switch_current(&host_pool.bsp.backend,current,peer->cpu.page)||
          !host_pool.bsp.ops.vmwrite(host_pool.bsp.ops.context,0x482e,ticks))fatal();
 *prev_page=current;*prev_resume=peer->l1_native->resume;
 peer->l1_native->resume=peer->cpu.launched;
 return true;
}
static void fmp_np_submit(void *c,unsigned owner,unsigned id){
 (void)c;fmp_submit(&host_pool.aps[owner-1],FMP_RUN,1,id);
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
static enum lvs_result fmp_np_wait_ap(void *c,unsigned owner,bool *valid_exit){
 (void)c;
 struct fmp_cpu *ap=&host_pool.aps[owner-1];
 if(!fmp_wait(ap))fatal();
 *valid_exit=false;
 if(ap->run==LVS_EXIT){ap->entries++;*valid_exit=!(ap->run_reason>>16);}
 return ap->run;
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
 if(owner){
  if(!fmp_call(owner,FMP_SWITCH,peer->cpu.page,prev_page))fatal();
 }else if(!lvb_switch_current(&host_pool.bsp.backend,peer->cpu.page,prev_page))fatal();
}
static enum lvs_result fmp_nested_run(struct nested_l1_context *local,bool pair){
 unsigned local_id=(unsigned)(local-firmware_vm.nested);
 const struct vmx_nested_parallel_io io={
  .ctx=&firmware_vm,.vcpu_count=FW_CPU_COUNT,.host_cpu_count=FMP_HOST_CPUS,
  .local_vcpu_id=local_id,.local_owner=fmp_owner(local_id),.pair=pair,
  .owner_of=fmp_np_owner,.peer_eligible=fmp_np_eligible,.prepare_peer=fmp_np_prepare,
  .submit_ap=fmp_np_submit,.run_bsp=fmp_np_run_bsp,.wait_ap=fmp_np_wait_ap,
  .account_overlap=fmp_np_account,.record_pair_overlap=fmp_np_pair_overlap,
  .record_all_overlap=fmp_np_all_overlap,.restore_peer=fmp_np_restore,
 };
 return vmx_nested_run_parallel_group(&io);
}
#endif
#endif
