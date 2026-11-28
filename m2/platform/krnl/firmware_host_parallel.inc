#include "smp_acpi.h"
#include "../include/syle/boot.h"
#include "smp_cpu.h"
#include "smp_boot_platform.inc"

#ifdef SYLE_M2_RUNTIME_PARALLEL
#define FMP_HOST_CPUS SYLE_HOST_CPU_COUNT
static unsigned fmp_owner(unsigned id){return id%FMP_HOST_CPUS;}
#else
#define FMP_HOST_CPUS SYLE_M2_VCPU_COUNT
#if defined(SYLE_M2_NESTED) || defined(FMP_EXIT_SNAPSHOT)
static unsigned fmp_owner(unsigned id){return id;}
#endif
#endif
_Static_assert(FMP_HOST_CPUS<=1+SMP_AP_LIMIT,"host AP count");
struct fmp_cpu {
 _Alignas(64) uint64_t request,done;
 unsigned id,online,ap_id,host_ipis,previous_ipis;
 struct smp_cpu_fault fault;
 struct lvb_context backend;
 struct lvh_ops ops;
 struct lvh_context host;
 uint64_t saved_cr4,a,b,value,run_reason,tsc_uncertainty;
 enum fmp_operation op;
 enum lvs_result run;
 bool ok,waking;
 uint64_t entries,l1_pairs,nested_pairs,overlap_ticks,shootdowns,nested_flushes;
#ifdef SYLE_M2_RUNTIME_PARALLEL
#ifdef SYLE_M2_NESTED
 bool register_burst_ok;
#endif
 unsigned entry_write_count;
 struct {uint32_t field;uint64_t value;} entry_writes[6];
#endif
 _Alignas(16) unsigned char stack[32768];
};
static struct fmp_cpu fmp_aps[FMP_HOST_CPUS-1];
static volatile uint32_t *fmp_lapic;
static bool fmp_x2apic;
static const char *fmp_fail_reason="FIRMWARE MANAGEMENT HOST AP UNAVAILABLE";
const char *firmware_managed_host_error(void){return fmp_fail_reason;}
static void fmp_wrmsr(unsigned n,uint64_t v){
 __asm__ volatile("wrmsr"::"c"(n),"a"((uint32_t)v),"d"((uint32_t)(v>>32)):"memory");
}
static uint32_t fmp_lapic_id(void){
 return fmp_x2apic?(uint32_t)msr(0x802):(fmp_lapic[0x20/4]>>24);
}
static void fmp_lapic_eoi(void){
 if(fmp_x2apic)fmp_wrmsr(0x80b,0);
 else fmp_lapic[0xb0/4]=0;
}
static void fmp_lapic_init_local(void){
 if(fmp_x2apic){
  uint64_t base=msr(0x1b);
  if(!(base&(1u<<10)))fmp_wrmsr(0x1b,base|(1u<<10)|(1u<<11));
  fmp_wrmsr(0x808,0);
  fmp_wrmsr(0x80f,(msr(0x80f)&~UINT64_C(0x1ff))|0x1ff);
 }else{
  fmp_lapic[0x80/4]=0;
  fmp_lapic[0xf0/4]=(fmp_lapic[0xf0/4]&~UINT32_C(0x1ff))|0x1ff;
 }
}
static bool fmp_send_ipi(uint32_t target,uint32_t command){
 if(fmp_x2apic){
  __asm__ volatile("mfence":::"memory");
  fmp_wrmsr(0x830,((uint64_t)target<<32)|command);
  return true;
 }
 return icr(fmp_lapic,target,command);
}
static unsigned fmp_bsp_id,fmp_selected;
static uint64_t fmp_cross_ipis,fmp_bsp_flushes,fmp_all_l1_overlaps,fmp_all_nested_overlaps;
#ifdef SYLE_M2_RUNTIME_PARALLEL
static bool fmp_stage_entry;
#endif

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
} win_round[FMP_HOST_CPUS];
static struct {uint64_t calls,ticks;} win_wait[FMP_RUN+1];
static enum lvs_result win_run(unsigned id,struct lvs_state *s,const struct lvs_ops *o){
 struct lvn_context *cpu=o->ctx;
 uint64_t start=fmp_tsc();
 enum lvs_result result=win_switch_run(id,s,o);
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
#define FMP_RUN_STATE(id,s,o) win_run(id,s,o)
#else
#define FMP_RUN_STATE(id,s,o) lvs_run(s,o)
#endif
static bool fmp_open_ap(struct fmp_cpu *ap){
 uint64_t cr0,cr4,low,high;
 if(!lvb_bind_owned(&ap->backend,&memory_ops,&ap->ops,true)||
    ap->backend.apic_id!=ap->ap_id||!lvb_is_owner(&ap->backend)||
#ifndef SYLE_M2_RUNTIME_PARALLEL
    !lvn_bind_ap(&firmware_aps[ap->id-1].native,&firmware_aps[ap->id-1].state_ops)||
#endif
    !ap->ops.read_msr(ap->ops.context,0x488,&low)||
    !ap->ops.read_msr(ap->ops.context,0x489,&high))return false;
 __asm__ volatile("mov %%cr4,%0":"=r"(ap->saved_cr4));
 cr4=ap->saved_cr4|0x2000;
 if((cr4&low)!=low||(cr4&~high)||(ap->saved_cr4&0x2000))return false;
 __asm__ volatile("mov %0,%%cr4"::"r"(cr4):"memory");
 if(!fwh_open(&ap->host,&ap->ops,&mem,(uintptr_t)(ap->stack+sizeof ap->stack),
              (uintptr_t)fallback))return false;
 __asm__ volatile("mov %%cr0,%0":"=r"(cr0));
 const struct lvp_caps *bsp=&host.caps,*caps=&ap->host.caps;
 return cr0==ap->host.host.cr0&&ap->host.basic==host.basic&&
        caps->pin==bsp->pin&&caps->primary==bsp->primary&&caps->secondary==bsp->secondary&&
        caps->entry==bsp->entry&&caps->exit==bsp->exit&&caps->ept==bsp->ept&&
        caps->cr0_fixed0==bsp->cr0_fixed0&&caps->cr0_fixed1==bsp->cr0_fixed1&&
        caps->cr4_fixed0==bsp->cr4_fixed0&&caps->cr4_fixed1==bsp->cr4_fixed1&&
        caps->physical_bits==bsp->physical_bits&&caps->timer_shift==bsp->timer_shift;
}
static bool fmp_close_ap(struct fmp_cpu *ap){
 if(ap->backend.bound&&(!lvb_is_owner(&ap->backend)||!lvh_close(&ap->host)))return false;
 if(ap->saved_cr4){
  uint64_t cr4;
  __asm__ volatile("mov %1,%%cr4;mov %%cr4,%0":"=r"(cr4):"r"(ap->saved_cr4):"memory");
  if(cr4!=ap->saved_cr4)return false;
 }
 ap->saved_cr4=0;
 ap->backend=(struct lvb_context){0};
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
 struct nested_l1_context *ctx=&nested_contexts[id];
 for(unsigned burst=0;burst<32&&vcpu->native.entry_status==1;burst++){
  uint64_t reason,info,flags,rip,len,cs,ar,base,block,vector,event;
  if(!lvb_read(&ap->backend,0x4402,&reason))return false;
  if(reason!=23&&reason!=25)break;
  if(!lvb_read(&ap->backend,0x440e,&info)||!lvb_read(&ap->backend,0x6820,&flags))return false;
  unsigned data=(info>>3)&15,field=(info>>28)&15;
  if(!(info&(1u<<10))||(flags&(512|256))||field==4||data==4)break;
  if(!lvb_read(&ap->backend,0x0802,&cs)||!lvb_read(&ap->backend,0x4816,&ar)||
     !lvb_read(&ap->backend,0x6808,&base)||!lvb_read(&ap->backend,0x4824,&block)||
     !lvb_read(&ap->backend,0x4408,&vector)||!lvb_read(&ap->backend,0x4016,&event)||
     !lvb_read(&ap->backend,0x440c,&len)||!lvb_read(&ap->backend,0x681e,&rip))return false;
  if((cs&3)||(ar&~UINT64_C(1))!=0xa09a||base||block||(vector>>31)||event||
     (len!=3&&len!=4)||rip>UINT64_MAX-len||((rip+len)>>47!=0&&(rip+len)>>47!=0x1ffff))break;
  struct nvmx_request request={.op=reason==23?NVMX_READ:NVMX_WRITE,.flags=flags};
  if(!vcpu_reg_read(vcpu->native.gpr,field,&request.field)||
     !vcpu_reg_read(vcpu->native.gpr,data,&request.value))return false;
  struct nvmx_result result=nvmx_execute(&ctx->vmcs,request);
  if(result.status!=NVMX_SUCCESS&&result.status!=NVMX_FAIL_VALID&&result.status!=NVMX_FAIL_INVALID)
   return false;
  if(result.status==NVMX_SUCCESS&&reason==23&&!vcpu_reg_write(vcpu->native.gpr,data,result.value))return false;
  if(!ap->ops.vmwrite(&ap->backend,0x6820,result.flags)||
     !ap->ops.vmwrite(&ap->backend,0x681e,rip+len))return false;
  ctx->last_field=request.field;
  ctx->irq0_cost.vmx_ops++;
  vcpu->entries++;ap->entries++;
  vcpu->native.resume=1;
  if(!lvn_enter(&vcpu->native))return false;
 }
 return true;
}

/* Called with this guest's FX/MSR bank installed and host IRQs disabled.
 * Finish the state capture and host restore even after a later entry fails. */
static bool fmp_nested_enter(void *native_context){
 struct firmware_ap_cpu *vcpu=(void*)((char*)native_context-
                                      offsetof(struct firmware_ap_cpu,native));
 unsigned id=(unsigned)(vcpu-firmware_aps)+1;
 struct fmp_cpu *ap=&fmp_aps[fmp_owner(id)-1];
 if(!lvn_enter(native_context))return false;
 ap->register_burst_ok=fmp_nested_register_burst(ap,vcpu,id);
 return true;
}
#endif
static bool fmp_run_ap(struct fmp_cpu *ap){
 if(!ap->host.ready||!ap->backend.current)return false;
 unsigned id=ap->id;
#ifdef SYLE_M2_RUNTIME_PARALLEL
 if(!ap->b||ap->b>=FW_CPU_COUNT||fmp_owner(ap->b)!=ap->id||
    (ap->backend.current!=firmware_aps[ap->b-1].page
#ifdef SYLE_M2_NESTED
     &&(!nested_enabled||ap->backend.current!=nested_contexts[ap->b].cpu.page)
#endif
    ))return false;
 id=(unsigned)ap->b;
#endif
 struct firmware_ap_cpu *vcpu=&firmware_aps[id-1];
#ifdef SYLE_M2_RUNTIME_PARALLEL
 for(unsigned i=0;i<ap->entry_write_count;i++)
  if(!ap->ops.vmwrite(ap->ops.context,ap->entry_writes[i].field,ap->entry_writes[i].value))return false;
 ap->entry_write_count=0;
#endif
#if defined(SYLE_M2_RUNTIME_PARALLEL) && defined(SYLE_M2_NESTED)
 if(ap->a!=1&&nested_enabled&&ap->backend.current==vcpu->page&&!vcpu->gp_pending&&
    vcpu->mode.ia32e&&(vcpu->mode.cr4&0x2000)&&nested_contexts[id].vmcs.active){
  struct lvs_ops batch_ops=vcpu->state_ops;
  batch_ops.enter=fmp_nested_enter;
  ap->register_burst_ok=true;
  ap->run=FMP_RUN_STATE(id,&vcpu->state,&batch_ops);
  if(!ap->register_burst_ok)return false;
 }else
#endif
 ap->run=FMP_RUN_STATE(id,&vcpu->state,&vcpu->state_ops);
 ap->run_reason=UINT64_MAX;
#ifdef FMP_EXIT_SNAPSHOT
 vcpu->exit_cached=0;
 if(ap->run==LVS_EXIT&&vcpu->native.entry_status==1){
  if(!lvb_read(&ap->backend,0x4402,&ap->run_reason))return false;
  vcpu->exit_fields[0]=ap->run_reason;
  unsigned count=FMP_COMMON_EXIT_FIELDS;
  switch(ap->run_reason){
  case 14:case 29:case 30:case 31:case 32:case 40:case 48:
   count=sizeof fmp_exit_fields/sizeof fmp_exit_fields[0];
   break;
  }
  if(ap->backend.current!=vcpu->page)count=0;
  for(unsigned i=1;i<count;i++)
   if(!lvb_read(&ap->backend,fmp_exit_fields[i],&vcpu->exit_fields[i]))return false;
  vcpu->exit_cached=count;
 }
#else
 if(ap->a&&ap->run==LVS_EXIT&&!lvb_read(&ap->backend,0x4402,&ap->run_reason))return false;
#endif
 uint64_t cr0,cr3,cr4;
 __asm__ volatile("mov %%cr0,%0":"=r"(cr0));
 __asm__ volatile("mov %%cr3,%0":"=r"(cr3));
 __asm__ volatile("mov %%cr4,%0":"=r"(cr4));
 return !vcpu->state.host_dirty&&cr0==ap->host.host.cr0&&
        cr3==ap->host.host.cr3&&cr4==ap->host.host.cr4;
}
static bool fmp_dispatch(struct fmp_cpu *ap){
 switch(ap->op){
#ifdef SYLE_M2_NESTED
 case FMP_READ_BATCH: case FMP_WRITE_BATCH: {
  struct nested_vmcs_batch *batch=(void*)(uintptr_t)ap->a;
  if(batch->count>LVP_MAX_FIELDS)return false;
  for(unsigned i=0;i<batch->count;i++){
   uint32_t f=batch->entry[i].field;
   if(ap->op==FMP_WRITE_BATCH?!ap->ops.vmwrite(ap->ops.context,f,batch->entry[i].value):
                              !lvb_read(&ap->backend,f,&batch->entry[i].value))return false;
  }
  return true;
 }
#endif
#ifdef SYLE_M2_RUNTIME_PARALLEL
 case FMP_BIND_VCPU: {
  if(!ap->a||ap->a>=FW_CPU_COUNT||fmp_owner(ap->a)!=ap->id)return false;
  struct firmware_ap_cpu *vcpu=&firmware_aps[ap->a-1];
  if(vcpu->page!=ap->b||!ap->ops.vmclear(ap->ops.context,vcpu->page)||
     !lvb_switch_current(&ap->backend,ap->backend.current,vcpu->page))return false;
  return lvn_bind_ap(&vcpu->native,&vcpu->state_ops)&&
         fwh_program_reset(&ap->host,(uintptr_t)(ap->stack+sizeof ap->stack),(uintptr_t)fallback);
 }
#endif
 case FMP_OPEN:return fmp_open_ap(ap);
 case FMP_CLOSE:return fmp_close_ap(ap);
 case FMP_READ:return lvb_read(&ap->backend,ap->a,&ap->value);
 case FMP_WRITE:return ap->ops.vmwrite(ap->ops.context,ap->a,ap->b);
 case FMP_SWITCH:return lvb_switch_current(&ap->backend,ap->a,ap->b);
 case FMP_CLEAR:return ap->ops.vmclear(ap->ops.context,ap->a);
 case FMP_SHOOTDOWN:
  if(!lvb_is_owner(&ap->backend))return false;
  /* fall through */
 case FMP_INVEPT:return ap->ops.invept(ap->ops.context,ap->a);
 case FMP_RESET:
#if defined(FMP_EXIT_SNAPSHOT) && !defined(SYLE_M2_RUNTIME_PARALLEL)
  firmware_aps[ap->id-1].exit_cached=0;
#endif
  return fwh_program_reset(&ap->host,(uintptr_t)(ap->stack+sizeof ap->stack),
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
 smp_cpu_init_at(ap->id-1,&ap->fault);
 uint64_t cr0,cr4;
 __asm__ volatile("mov %%cr0,%0":"=r"(cr0));
 __asm__ volatile("mov %%cr4,%0":"=r"(cr4));
 cr0|=0x20;
 cr4|=0x600;
 __asm__ volatile("mov %0,%%cr0;mov %1,%%cr4"::"r"(cr0),"r"(cr4):"memory");
 fmp_lapic_init_local();
 if(fmp_lapic_id()!=ap->ap_id)for(;;)__asm__ volatile("cli;hlt");
 smp_cpu_set_ipi(fmp_interrupt,ap);
 __atomic_store_n(&ap->online,1,__ATOMIC_RELEASE);
 uint64_t last=0;
 for(;;){
  uint64_t request=__atomic_load_n(&ap->request,__ATOMIC_ACQUIRE);
  if(request==last){
   if(ap->host.active)__asm__ volatile("pause");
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
 if(!__atomic_load_n(&ap->fault.valid,__ATOMIC_ACQUIRE))return false;
 log_text("FMG.HOST_AP_FAULT vector=");log_hex(ap->fault.vector);
 log_text(" error=");log_hex(ap->fault.error);
 log_text(" rip=");log_hex(ap->fault.rip);
 log_text(" operation=");log_hex(ap->op);log_text("\n");
 return true;
}
bool firmware_managed_host_start(const struct syle_boot_info *boot){
 uint32_t a,b,c,d;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1),"c"(0));
 if(!(c&(1u<<5))||!(d&(1u<<9)))return false;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000000),"c"(0));
 if(a<0x80000001)return false;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000001),"c"(0));
 if((d&0x20100000)!=0x20100000)return false;
 const uint64_t apic=msr(0x1b);
 struct smp_acpi_topology top;
 fmp_x2apic=(apic&0xd00)==0xd00;
 if((apic&0xd00)!=0x900&&!fmp_x2apic){
  fmp_fail_reason="HOST AP FAIL: APIC_MODE";
  log_text("FMG.HOST_APIC_MODE apic_base=");log_hex(apic);log_text("\n");return false;
 }
 fmp_bsp_id=fmp_x2apic?(uint32_t)msr(0x802):cpu_id();
 if(!low_owned(boot)){
  fmp_fail_reason="HOST AP FAIL: TRAMPOLINE_RANGE";
  log_text("FMG.HOST_TRAMPOLINE_UNAVAILABLE base=");log_hex(boot->ap_trampoline.base);log_text("\n");return false;
 }
 if(!smp_acpi_discover_at_least(boot->acpi_rsdp,fmp_bsp_id,FMP_HOST_CPUS,
                                read_physical,(void*)boot,&top)||
    top.lapic_base!=(apic&UINT64_C(0xfffff000))){
  fmp_fail_reason="HOST AP FAIL: ACPI_MADT_TOPOLOGY";
  log_text("FMG.HOST_APIC_TOPOLOGY_UNAVAILABLE\n");return false;
 }
 fmp_lapic=(void*)(uintptr_t)top.lapic_base;
 struct smp_cpu_boot launch[FMP_HOST_CPUS-1];
 for(unsigned id=1;id<FMP_HOST_CPUS;id++){
  struct fmp_cpu *ap=&fmp_aps[id-1];
  ap->id=id;
  ap->ap_id=top.ap_ids[id-1];
  launch[id-1]=(struct smp_cpu_boot){ap->ap_id,(uintptr_t)(ap->stack+sizeof ap->stack),ap};
 }
 const uint64_t low=boot->ap_trampoline.base;
 if(!smp_bootstrap_prepare_many(paging_phys_to_virt(low),low,paging_root(),fmp_ap,
                               launch,FMP_HOST_CPUS-1)||
    !paging_smp_prepare(low,top.lapic_base)||
    fmp_lapic_id()!=fmp_bsp_id){
  fmp_fail_reason="HOST AP FAIL: TRAMPOLINE_SETUP";
  log_text("FMG.HOST_TRAMPOLINE_SETUP_FAILED\n");return false;
 }
 paging_note_ap_start();
 log_text("[1/6] SMP: Starting host AP cores...\n");
 const uint32_t sipi=0x600|(low>>12);
 for(unsigned id=1;id<FMP_HOST_CPUS;id++){
  struct fmp_cpu *ap=&fmp_aps[id-1];
  if(!fmp_send_ipi(ap->ap_id,0xc500)||!delay(11932)||
     !fmp_send_ipi(ap->ap_id,0x8500)||!delay(239)||
     !fmp_send_ipi(ap->ap_id,sipi)||!delay(239)||
     !fmp_send_ipi(ap->ap_id,sipi)){
   fmp_fail_reason="HOST AP FAIL: INIT_SIPI_SEND";
   log_text("FMG.HOST_START_IPI_FAILED ap=");log_hex(ap->ap_id);log_text("\n");return false;
  }
  unsigned attempt=0;
  while(!__atomic_load_n(&ap->online,__ATOMIC_ACQUIRE)){
   if(attempt++==2000||fmp_faulted(ap)||!delay(1193)){
    fmp_fail_reason="HOST AP FAIL: AP_NOT_ONLINE";
    log_text("FMG.HOST_AP_NOT_ONLINE ap=");log_hex(ap->ap_id);log_text("\n");return false;
   }
  }
  log_text("FMG.HOST_CPUS bsp=");log_hex(fmp_bsp_id);log_text(" ap=");log_hex(ap->ap_id);
  log_text(" l1_cpu=");log_hex(id);log_text("\n");
 }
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
 ap->waking=!ap->host.active;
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
 struct fmp_cpu *ap=&fmp_aps[id-1];
 fmp_submit(ap,op,a,b);
 return fmp_wait(ap);
}
/* Bound cross-core timestamp skew by the shortest measured round trip. */
static void fmp_calibrate_tsc(unsigned id){
 struct fmp_cpu *ap=&fmp_aps[id-1];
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
  struct fmp_cpu *ap=&fmp_aps[id-1];
  log_text("FMG.HOST_PARALLEL ap_entries=");log_hex(ap->entries);
  log_text(" l1_cpu=");log_hex(id);
  log_text(" l1_overlap_pairs=");log_hex(ap->l1_pairs);
  log_text(" l2_overlap_pairs=");log_hex(ap->nested_pairs);
  log_text(" l2_overlap_tsc=");log_hex(ap->overlap_ticks);
  log_text(" host_tsc_uncertainty=");log_hex(ap->tsc_uncertainty);
  log_text(" cross_ipis=");log_hex(fmp_cross_ipis);
  log_text(" shared_ept_ack=");log_hex(ap->shootdowns);
  log_text(" host_ipi_ack=");log_hex(ap->host_ipis);
  log_text(" bsp_l2_invept=");log_hex(fmp_bsp_flushes);
  log_text(" ap_l2_invept=");log_hex(ap->nested_flushes);
  log_text(" all_l1_overlap_groups=");log_hex(fmp_all_l1_overlaps);
  log_text(" all_l2_overlap_groups=");log_hex(fmp_all_nested_overlaps);
  log_text(" ap_vmx_active=");log_hex(ap->host.active);
  log_text(" ap_vmxon=");log_hex(ap->host.vmxon_page);
  log_text(" ap_vmcs=");log_hex(ap->host.vmcs_page);log_text("\n");
  ap->entries=ap->l1_pairs=ap->nested_pairs=ap->overlap_ticks=ap->shootdowns=ap->nested_flushes=0;
 }
 fmp_cross_ipis=fmp_bsp_flushes=fmp_all_l1_overlaps=fmp_all_nested_overlaps=0;
}

static bool fmp_quiescent(void){
 if(fmp_selected||fmp_bsp_id!=fmp_lapic_id())return false;
 for(unsigned i=0;i<FMP_HOST_CPUS-1;i++){
  struct fmp_cpu *ap=&fmp_aps[i];
  if(!fmp_idle(ap)||!__atomic_load_n(&ap->online,__ATOMIC_ACQUIRE)||fmp_faulted(ap))return false;
 }
 return true;
}
#ifdef FMP_EXIT_SNAPSHOT
static uint64_t *fmp_cached_field(uint32_t field){
 struct firmware_ap_cpu *vcpu=&firmware_aps[fmp_selected-1];
 if(fmp_aps[fmp_owner(fmp_selected)-1].backend.current!=vcpu->page)return NULL;
 for(unsigned i=0;i<vcpu->exit_cached;i++)
  if(fmp_exit_fields[i]==field)return &vcpu->exit_fields[i];
 return NULL;
}
static bool fmp_read(uint32_t field,uint64_t *value){
 unsigned owner=fmp_owner(fmp_selected);
 if(!owner)return lvb_read(&backend,field,value);
 const uint64_t *cached=fmp_cached_field(field);
 if(cached){*value=*cached;return true;}
 if(!fmp_call(owner,FMP_READ,field,0))return false;
 *value=fmp_aps[owner-1].value;
 return true;
}
static bool fmp_write(uint32_t field,uint64_t value){
 unsigned owner=fmp_owner(fmp_selected);
 if(!owner)return ops.vmwrite(ops.context,field,value);
#ifdef SYLE_M2_RUNTIME_PARALLEL
 if(fmp_stage_entry){
  struct fmp_cpu *ap=&fmp_aps[owner-1];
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
#ifdef SYLE_M2_RUNTIME_PARALLEL
static bool fmp_switch(uint64_t from,uint64_t to){
#ifdef SYLE_M2_NESTED
 if(nested_enabled&&nested_current->cpu.page&&
    (from==nested_current->cpu.page||to==nested_current->cpu.page)){
  unsigned id=nested_current-nested_contexts,owner=fmp_owner(id);
  if(fmp_selected!=id)return false;
  if(id)firmware_aps[id-1].exit_cached=0;
  return owner?fmp_call(owner,FMP_SWITCH,from,to):lvb_switch_current(&backend,from,to);
 }
#endif
 if(fmp_selected){
  unsigned owner=fmp_owner(fmp_selected);
  if(from!=firmware_aps[fmp_selected-1].page||to!=host.vmcs_page)return false;
  if(owner){
   if(fmp_aps[owner-1].backend.current!=from||backend.current!=to)return false;
  }else if(!lvb_switch_current(&backend,from,to))return false;
  fmp_selected=0;
  return true;
 }
 if(from!=host.vmcs_page||backend.current!=from||!firmware_ap_id||
    firmware_ap_id>=FW_CPU_COUNT||to!=firmware_ap.page)return false;
 unsigned owner=fmp_owner(firmware_ap_id);
 if(owner){
  uint64_t current=fmp_aps[owner-1].backend.current;
  if(current!=to&&!fmp_call(owner,FMP_SWITCH,current,to))return false;
 }else if(!lvb_switch_current(&backend,from,to))return false;
 fmp_selected=firmware_ap_id;
 return true;
}
static bool fmp_reset_vcpu(unsigned id){
 unsigned owner=fmp_owner(id);
 firmware_aps[id-1].exit_cached=0;
 return owner?fmp_call(owner,FMP_RESET,0,0):
              fwh_program_reset(&host,(uintptr_t)(fallback_stack+sizeof fallback_stack),(uintptr_t)fallback);
}
#else
#ifndef FMP_EXIT_SNAPSHOT
static bool fmp_read(uint32_t field,uint64_t *value){
 if(!fmp_selected)return lvb_read(&backend,field,value);
 if(!fmp_call(fmp_selected,FMP_READ,field,0))return false;
 *value=fmp_aps[fmp_selected-1].value;
 return true;
}
static bool fmp_write(uint32_t field,uint64_t value){
 return fmp_selected?fmp_call(fmp_selected,FMP_WRITE,field,value):ops.vmwrite(ops.context,field,value);
}
#endif
static bool fmp_switch(uint64_t from,uint64_t to){
 if(fmp_selected){
  struct fmp_cpu *ap=&fmp_aps[fmp_selected-1];
  if(from==ap->host.vmcs_page&&to==host.vmcs_page){
   if(ap->backend.current!=from||backend.current!=to)return false;
   fmp_selected=0;
   return true;
  }
  return fmp_call(fmp_selected,FMP_SWITCH,from,to);
 }
 if(from==host.vmcs_page){
  for(unsigned id=1;id<FMP_HOST_CPUS;id++){
   struct fmp_cpu *ap=&fmp_aps[id-1];
   if(to!=ap->host.vmcs_page)continue;
   if(backend.current!=from||ap->backend.current!=to)return false;
   fmp_selected=id;
   return true;
  }
 }
 return lvb_switch_current(&backend,from,to);
}
#endif
static bool fmp_shared_invept(void){
 for(unsigned i=0;i<FMP_HOST_CPUS-1;i++)
  if(!fmp_idle(&fmp_aps[i]))return false;
 if(!ops.invept(ops.context,mem.eptp))return false;
 for(unsigned i=0;i<FMP_HOST_CPUS-1;i++)
  if(fmp_aps[i].host.active)fmp_submit(&fmp_aps[i],FMP_SHOOTDOWN,mem.eptp,0);
 bool ok=true;
 for(unsigned i=0;i<FMP_HOST_CPUS-1;i++){
  struct fmp_cpu *ap=&fmp_aps[i];
  if(!ap->host.active)continue;
  if(fmp_wait(ap))ap->shootdowns++;
  else ok=false;
 }
 return ok;
}
static enum lvs_result fmp_run_remote(void){
 unsigned owner=fmp_selected;
#ifdef SYLE_M2_RUNTIME_PARALLEL
 owner=fmp_owner(fmp_selected);
 if(!owner)return lvs_run(&firmware_ap.state,&firmware_ap.state_ops);
#endif
 if(!fmp_call(owner,FMP_RUN,0,fmp_selected))fatal();
 struct fmp_cpu *ap=&fmp_aps[owner-1];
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
static void fmp_count_overlap(unsigned mask,bool nested){
 uint64_t begin=native.entry_tsc,end=native.exit_tsc,uncertainty=0;
 for(unsigned id=1;id<FMP_HOST_CPUS;id++){
  if(!(mask&(1u<<id)))continue;
  struct fmp_cpu *ap=&fmp_aps[id-1];
  const struct lvn_context *remote=&firmware_aps[id-1].native;
  uint64_t overlap=fmp_overlap(&native,remote,ap->tsc_uncertainty);
  if(overlap){
   if(nested){ap->nested_pairs++;ap->overlap_ticks+=overlap;}
   else ap->l1_pairs++;
  }
  if(remote->entry_tsc>begin)begin=remote->entry_tsc;
  if(remote->exit_tsc<end)end=remote->exit_tsc;
  if(ap->tsc_uncertainty>uncertainty)uncertainty=ap->tsc_uncertainty;
 }
 /* Both ends of the common interval can come from remote clocks. */
 if(mask==(1u<<FMP_HOST_CPUS)-1&&end>begin&&end-begin>8192&&
    (end-begin-8192)/2>uncertainty){
  if(nested)fmp_all_nested_overlaps++;
  else fmp_all_l1_overlaps++;
 }
}
static void fmp_l1_group_run(unsigned mask,enum lvs_result *bsp_result){
 for(unsigned id=1;id<FMP_HOST_CPUS;id++)
  if(mask&(1u<<id))fmp_submit(&fmp_aps[id-1],FMP_RUN,1,0);
 if(bsp_result)*bsp_result=FMP_RUN_STATE(0,&state,&state_ops);
 unsigned entered=1;
 for(unsigned id=1;id<FMP_HOST_CPUS;id++){
  if(!(mask&(1u<<id)))continue;
  struct fmp_cpu *ap=&fmp_aps[id-1];
  if(!fmp_wait(ap))fatal();
  if(ap->run==LVS_EXIT){
   ap->entries++;
   if(!(ap->run_reason>>16))entered|=1u<<id;
  }
 }
 if(!safe())fatal();
 uint64_t reason;
 if(bsp_result&&*bsp_result==LVS_EXIT&&lvb_read(&backend,0x4402,&reason)&&!(reason>>16))
  fmp_count_overlap(entered,false);
}

#endif /* fixed one-to-one host profile */

#ifdef SYLE_M2_NESTED
static bool fmp_vmcs_batch(struct nested_vmcs_batch *batch,bool write){
 return fmp_call(fmp_owner(fmp_selected),write?FMP_WRITE_BATCH:FMP_READ_BATCH,(uintptr_t)batch,0);
}
static bool fmp_nested_invept(unsigned id,uint64_t eptp){
 id=fmp_owner(id);
 if(id){
  if(!fmp_call(id,FMP_INVEPT,eptp,0))return false;
  fmp_aps[id-1].nested_flushes++;
 }else{
  if(!ops.invept(ops.context,eptp))return false;
  fmp_bsp_flushes++;
 }
 return true;
}
#ifndef SYLE_M2_RUNTIME_PARALLEL
static bool fmp_owner_switch(unsigned id,uint64_t from,uint64_t to){
 return id?fmp_call(id,FMP_SWITCH,from,to):lvb_switch_current(&backend,from,to);
}

#if defined(SYLE_M2_WINDOWS) && defined(SYLE_M2_NESTED)
static bool nested_win_has_event(unsigned id);
#endif
/* Prepare suspended peers without changing the coordinator's current owner.
 * Each submitted VM-entry finishes before any of these exits is emulated.
 * A prefetched exit is consumed once, in that vCPU's normal dispatch slot. */
static enum lvs_result fmp_nested_run(struct nested_l1_context *local,bool pair){
 const unsigned owner=local-nested_contexts;
 if(!pair)return owner?fmp_run_remote():FMP_RUN_STATE(0,&state,&state_ops);
 bool run[NESTED_L1_CPUS]={0};
 unsigned entered=0;
 uint32_t resume[NESTED_L1_CPUS];
 enum lvs_result outcomes[NESTED_L1_CPUS];
 run[owner]=true;
 for(unsigned id=0;id<NESTED_L1_CPUS;id++){
  struct nested_l1_context *peer=&nested_contexts[id];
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
  if(!(id?fmp_call(id,FMP_WRITE,0x482e,ticks):ops.vmwrite(ops.context,0x482e,ticks)))fatal();
  resume[id]=peer->l1_native->resume;
  peer->l1_native->resume=peer->cpu.launched;
  run[id]=true;
 }
 for(unsigned id=1;id<NESTED_L1_CPUS;id++)
  if(run[id])fmp_submit(&fmp_aps[id-1],FMP_RUN,1,0);
 if(run[0])outcomes[0]=FMP_RUN_STATE(0,&state,&state_ops);
 for(unsigned id=1;id<NESTED_L1_CPUS;id++){
  if(!run[id])continue;
  struct fmp_cpu *ap=&fmp_aps[id-1];
  if(!fmp_wait(ap))fatal();
  outcomes[id]=ap->run;
  if(ap->run==LVS_EXIT)ap->entries++;
  if(ap->run==LVS_EXIT&&!(ap->run_reason>>16))entered|=1u<<id;
 }
 if(!safe())fatal();
 uint64_t reason;
 if(run[0]&&outcomes[0]==LVS_EXIT&&lvb_read(&backend,0x4402,&reason)&&!(reason>>16))
  fmp_count_overlap(entered|1u,true);
 for(unsigned id=0;id<NESTED_L1_CPUS;id++){
  if(!run[id]||id==owner)continue;
  struct nested_l1_context *peer=&nested_contexts[id];
  peer->l1_native->resume=resume[id];
  peer->entry.outcome=outcomes[id];
  peer->entry.prefetched=true;
  if(!fmp_owner_switch(id,peer->cpu.page,*peer->l1_page))fatal();
 }
 return outcomes[owner];
}
#else
#include "firmware_runtime_nested.inc"
#endif
#endif
