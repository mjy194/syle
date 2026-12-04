#include "../hvpp/vm/devices/pio_adapters.h"
#include "arch/x86/vmx/io_instruction.h"
static bool firmware_apic_mov(const struct fmm_memory *m,const struct fat_exit *e,
                              const uint64_t *g,struct guest_mmio_mov *mov){
 return firmware_device_mov(m,e,g,mov,0xfee00000,4);
}
static bool linux_imcr_io(uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 uint8_t bytes[15];size_t n=io_instruction_fetch(rip,bytes);
 unsigned port=q>>16;
 if((q&7)||!vmx_scalar_io_encoding(q,len,bytes,n)||(!(q&64)&&(uint16_t)g[3]!=port))return false;
 if(port==0x22&&(q&8))return false;
 if(port==0x23&&firmware_vm.smp.imcr_index!=0x70)return false;
 if(!wr(0x681e,rip+len))return false;
 if(port==0x22)firmware_vm.smp.imcr_index=g[0];
 else if(q&8)g[0]=(g[0]&~UINT64_C(255))|firmware_vm.smp.imcr;
 else firmware_vm.smp.imcr=g[0]&1;
 return true;
}
static struct guest_apic *firmware_lapic(unsigned id){
 return id?&firmware_vm.aps[id-1].execution.lapic:&firmware_vm.bsp.lapic;
}
static bool linux_lapic_poll(unsigned id,uint64_t *now){
 struct guest_apic *apic=firmware_lapic(id);
 if(firmware_vm.bsp.firmware_apic.reference<firmware_vm.bsp.firmware_apic.clock.timer.origin)return false;
 uint64_t elapsed=firmware_vm.bsp.firmware_apic.reference-firmware_vm.bsp.firmware_apic.clock.timer.origin;
 if(elapsed>UINT64_MAX/(10*LAPIC_TIMER_BASE_TICKS))return false;
 *now=elapsed*10*LAPIC_TIMER_BASE_TICKS;
 /* A descheduled vCPU can miss several periodic deadlines, or a new
  * period can expire with its vector already in IRR. Keep the excess in
  * the timer device and offer one edge whenever IRR has room again. */
 uint64_t *backlog=&firmware_vm.smp.timer_backlog[id];
 unsigned vector=apic->timer.lvt&255;
 uint32_t bit=UINT32_C(1)<<(vector%32);
 bool pending=(apic->irq.irr[vector/32]&bit)!=0;
#if defined(SYLE_TRACE_L2_CLOCK) || defined(SYLE_TRACE_L1_LATENCY)
 const uint64_t deadline=apic->timer.deadline;
#endif
 if(!guest_apic_poll(apic,*now))return false;
#ifdef SYLE_TRACE_L1_LATENCY
 struct l1_latency *trace=&l1_latency[id];
 if(trace->active&&apic->timer.last_expirations&&(apic->irq.svr&0x100)&&
    !(apic->timer.lvt&0x10000)){
  uint64_t late=(*now-deadline)/(10*LAPIC_TIMER_BASE_TICKS);
  if(late>trace->poll_delay_max)trace->poll_delay_max=late;
  if(!trace->irq_pending)trace->irq_pending=firmware_vm.bsp.firmware_apic.reference;
  if(apic->timer.lvt&0x20000)trace->timer_periodic+=apic->timer.last_expirations;
  else trace->timer_oneshot++;
 }
#endif
#ifdef SYLE_TRACE_L2_CLOCK
 if(vector==0xec&&!(apic->timer.lvt&(1u<<16))&&apic->timer.last_expirations){
  struct nested_timer_counters *t=&nested_timer_counters[id];
  uint64_t late=(*now-deadline)/(10*LAPIC_TIMER_BASE_TICKS);
  t->l1_expired+=apic->timer.last_expirations;
  t->l1_batched+=apic->timer.last_expirations-1;
  t->l1_late_ticks+=late;
  if(late>t->l1_max_late)t->l1_max_late=late;
 }
#endif
 if(!(apic->irq.svr&0x100)||(apic->timer.lvt&0x30000)!=0x20000){
  *backlog=0;
  return true;
 }
 uint64_t expired=apic->timer.last_expirations;
 if(expired){
  uint64_t excess=expired-!pending;
  if(excess>UINT64_MAX-*backlog)return false;
  *backlog+=excess;
 }else if(*backlog&&!pending){
  if(!guest_apic_enqueue(apic,vector,false))return false;
  --*backlog;
 }
 return true;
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
static bool linux_lapic_before(unsigned id,unsigned *injected){
 struct guest_apic *apic=firmware_lapic(id);
 uint8_t vector;uint64_t flags,block,event,now;
 if(!linux_lapic_poll(id,&now))return false;
#ifdef SYLE_WINDOWS_GUEST
 win_pmu_interrupt(id?&firmware_vm.aps[id-1].execution.native:&firmware_vm.bsp.native,apic);
 if(apic->nmi_pending){
  if(!win_nmi_before(id?&firmware_vm.aps[id-1].execution:&firmware_vm.bsp,injected))return false;
  if(*injected)return true;
 }
#endif
 bool selected=guest_apic_select(apic,&vector);
 if(selected&&(!rd(0x6820,&flags)||!rd(0x4824,&block)||!rd(0x4016,&event)))return false;
 if(!selected||!(flags&512)||(block&3)||event){
#ifdef SYLE_TRACE_L1_LATENCY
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
#endif
  return true;
 }
 struct firmware_vcpu_execution *execution=id?&firmware_vm.aps[id-1].execution:&firmware_vm.bsp;
 if(!vcpu_event_stage_irq(&execution->event_commit,apic,vector,0,pic_write))return false;
 *injected=vector;return true;
}
static bool linux_lapic_after(unsigned id,unsigned vector,uint64_t reason,uint64_t vectoring,bool host_safe_exit){
 struct guest_apic *apic=firmware_lapic(id);
 struct firmware_vcpu_execution *execution=id?&firmware_vm.aps[id-1].execution:&firmware_vm.bsp;
 if(!vcpu_event_commit(&execution->event_commit,apic,vector,host_safe_exit,reason,vectoring,0,pic_write))return false;
#ifdef SYLE_TRACE_WINDOWS_IPI
 uint8_t source=win_pending_ipi[id][vector];
 if(source){
  win_ipi_profile.accepted[source-1][id]++;
  win_pending_ipi[id][vector]=0;
 }
#endif
#ifdef SYLE_TRACE_L1_LATENCY
 struct l1_latency *trace=&l1_latency[id];
 if(trace->active&&trace->irq_pending&&vector==(apic->timer.lvt&255)){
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
static bool linux_lapic_register(unsigned id,uint32_t off,bool write,uint32_t *value){
 struct guest_apic *apic=firmware_lapic(id);
 uint64_t now;if(!linux_lapic_poll(id,&now))return false;
 uint32_t old_lvt=apic->timer.lvt;
 struct guest_apic_effect effect={0};
 if(!syle_lapic_register_mmio(apic,off,write,value,now,&effect))return false;
#ifdef SYLE_WINDOWS_GUEST
 if(id&&write&&off==0x80&&firmware_vm.aps[id-1].execution.tpr.value)
  *firmware_vm.aps[id-1].execution.tpr.value=apic->irq.tpr;
 if(effect.level&&!ioapic_eoi(&firmware_vm.devices.state->ioapic.io,effect.vector))return false;
#endif
 if(write&&off==0xf0&&!id)firmware_vm.smp.svr_changes++;
 if(write&&(off==0x380||apic->timer.lvt!=old_lvt))
  firmware_vm.smp.timer_backlog[id]=0;
 return true;
}
static bool linux_bsp_mmio(const struct fmm_memory *m,const struct fat_exit *e){
 struct guest_mmio_mov mov;
 if(!firmware_apic_mov(m,e,firmware_vm.bsp.native.gpr,&mov))return false;
 uint32_t off=e->physical-0xfee00000,value=mov.store_value;
 if(!firmware_vm.smp.handoff){
  if(!mov.write)return fiap_mmio(&firmware_vm.bsp.firmware_apic.device,&firmware_vm.bsp.irq_session,firmware_vm.bsp.native.gpr,m,e,0,pic_write)==FAT_COMMITTED;
  if(off!=0xf0||(value&0x100)||
     !firmware_lapic_prepare_handoff(&firmware_vm.bsp.lapic,&firmware_vm.bsp.firmware_apic.device.apic,
      &firmware_vm.bsp.irq_session,firmware_vm.bsp.firmware_apic.clock.timer.origin,
      firmware_vm.bsp.legacy_pic.runtime.inflight||firmware_vm.bsp.legacy_pic.window||firmware_vm.bsp.irq_window.armed))return false;
  firmware_vm.smp.handoff=true;
 }
 if(!linux_lapic_register(0,off,mov.write,&value))return false;
 if(!mov.write&&!reg_write(mov.reg,value))return false;
 return (!(e->rflags&0x10000)||wr(0x6820,e->rflags&~UINT64_C(0x10000)))&&wr(0x681e,mov.next_rip);
}
static bool firmware_ap_init(void){
 if(!FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page))return false;
 /* INIT preserves the FP image, MSR bank, cache control bits and PAT. */
 uint64_t cache_bits=firmware_ap.execution.mode.cr0&UINT64_C(0x60000000),pat;
 struct cpu_control_state reset={.cr0=cache_bits|16};
 bool ok=rd(0x2804,&pat)&&
#ifdef SYLE_HOST_PARALLEL
         fmp_reset_vcpu(firmware_vm.selected_ap)&&
#else
         fwh_program_reset(&host_pool.bsp.host,(uintptr_t)(fallback_stack+sizeof fallback_stack),(uintptr_t)fallback)&&
#endif
         wr(0x2804,pat)&&
         commit_vcpu_mode(&firmware_ap.execution.mode,&reset)&&(!firmware_vm.smp.handoff||wr(0x4004,
#ifdef SYLE_WINDOWS_GUEST
    win_irq_active()?0x40:
#endif
    0x42));
#ifdef SYLE_WINDOWS_GUEST
 if(ok&&win_irq_active()){
  ok=win_tpr_bind(&firmware_ap.execution.tpr,0);
#ifdef SYLE_HOST_PARALLEL
  if(ok)ok=win_bind_lists(firmware_vm.selected_ap)&&win_enable_msr_bitmap();
  if(ok&&firmware_vm.interrupts.native_pause)ok=win_allow_native_pause();
#endif
 }
#endif
 if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
 if(!ok)return false;
 for(unsigned i=0;i<15;i++)firmware_ap.execution.native.gpr[i]=host_pool.bsp.host.plan.gpr[i];
 firmware_ap.execution.native.cr2=0;
#ifdef SYLE_DEBUG_L1_PF
 firmware_ap.execution.debug_pf=(struct vcpu_debug_pf){0};
#endif
#ifdef SYLE_WINDOWS_GUEST
 firmware_ap.win_tsc=(struct win_tsc_binding){0};
 firmware_ap.execution.native_paging=false;
 firmware_ap.spin_rip=firmware_ap.spin_retry=0;
#endif
 firmware_ap.execution.debug=(struct fbd_bank){0};
 firmware_vm.smp.timer_backlog[firmware_vm.selected_ap]=0;
#ifdef SYLE_TRACE_WINDOWS_IPI
 for(unsigned v=0;v<256;v++)win_pending_ipi[firmware_vm.selected_ap][v]=0;
#endif
 guest_apic_init_mode(&firmware_ap.execution.lapic,0,false);
 firmware_ap.timer=(struct ft100_mmio){0};
 if(!ft100_mmio_init(&firmware_ap.timer,firmware_vm.bsp.firmware_apic.epoch,firmware_vm.bsp.firmware_apic.reference,clock_source.max_gap))return false;
 firmware_ap.execution.gp=(struct vcpu_gp_event){0};
 firmware_ap.initialized=true;
 firmware_ap.runnable=false;
 firmware_ap.halt_if=false;
#ifdef SYLE_RUNTIME_SMP
 firmware_ap.pause_until=0;
 firmware_ap.tsc_sequence=0;
#endif
 firmware_ap.starts++;
 return true;
}
/* Route the ICR before the target is next entered on its VMCS owner. */
static bool firmware_lapic_ipi(unsigned sender,uint32_t high,uint32_t command){
 bool nmi=((command>>8)&7)==4;
 if(nmi){
#ifdef SYLE_WINDOWS_GUEST
  if(command&~UINT32_C(0xc4cff))return false;
#else
  return false;
#endif
 }else if(command&~UINT32_C(0xc48ff)||(command&255)<16)return false;
 unsigned shorthand=(command>>18)&3,dest=high>>24;
 unsigned first=0,end=FW_CPU_COUNT;
 bool logical=(command&0x800)!=0;
 if(shorthand==1||(!shorthand&&!logical&&dest!=255)){
  first=shorthand?sender:dest;
  if(first>=end)return true;
  end=first+1;
 }
 for(unsigned id=first;id<end;id++){
  struct guest_apic *target=firmware_lapic(id);
  if(!guest_apic_target(sender,id,target->dfr,target->ldr,dest,command))continue;
  if(nmi){
   if(!id)perf_queue("ipi_nmi",2,sender);
   target->nmi_pending=true;
   continue;
  }
#ifdef SYLE_TRACE_WINDOWS_IPI
  unsigned v=command&255;
  bool fresh=!(target->irq.irr[v/32]&(UINT32_C(1)<<(v%32)));
#endif
  if((command&255)<32){
   if(!lapic_enqueue_fixed(&target->irq,command&255))return false;
  }else if(!guest_apic_enqueue(target,command&255,false))return false;
  if(!id)perf_queue("ipi",command&255,sender);
#ifdef SYLE_TRACE_WINDOWS_IPI
  if(fresh&&id&&sender&&id!=sender)win_pending_ipi[id][v]=sender+1;
#endif
#ifdef SYLE_HOST_PARALLEL
#ifdef SYLE_RUNTIME_PARALLEL
  if(fmp_owner(id)!=fmp_owner(sender))host_pool.cross_ipis++;
#else
  if(id!=sender)host_pool.cross_ipis++;
#endif
#endif
 }
 return true;
}
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_NESTED_VMX)
static bool nested_lapic_register(unsigned id,unsigned off,bool write,uint32_t *value){
 if(!firmware_vm.smp.handoff||id>=FW_CPU_COUNT)return false;
 if(off==0x20&&!write){*value=id<<24;return true;}
 if(off!=0x300&&off!=0x310){
  if(!id)return win_bsp_lapic_register(off,write,value);
  return linux_lapic_register(id,off,write,value);
 }
 struct guest_apic *apic=firmware_lapic(id);
 uint32_t high=id?(uint32_t)(apic->icr>>32):firmware_vm.smp.icr_high;
 uint32_t low=id?(uint32_t)apic->icr:firmware_vm.smp.icr_low;
 if(!write){*value=off==0x310?high:low;return true;}
 if(off==0x310)high=*value&0xff000000;
 else{
  if(!firmware_lapic_ipi(id,high,*value))return false;
  low=*value;
 }
 if(id)apic->icr=((uint64_t)high<<32)|low;
 else{firmware_vm.smp.icr_low=low;firmware_vm.smp.icr_high=high;}
 return true;
}
static bool nested_win_cr8(unsigned id,bool write,uint64_t *value){
 if(!win_irq_active()||id>=FW_CPU_COUNT)return false;
 struct guest_apic *apic=firmware_lapic(id);
 if(!write){*value=apic->irq.tpr>>4;return true;}
 if(*value>15)return false;
 uint8_t tpr=(uint8_t)(*value<<4);
 if(!id)perf_priority("nested_cr8",apic->irq.tpr,tpr,0);
 apic->irq.tpr=tpr;
 if(!id){
  if(firmware_vm.bsp.tpr.value)*firmware_vm.bsp.tpr.value=tpr;
 }else if(firmware_vm.aps[id-1].execution.tpr.value){
  *firmware_vm.aps[id-1].execution.tpr.value=tpr;
 }
 return true;
}
static bool nested_win_has_event(unsigned id){
 if(!win_irq_active()||id>=FW_CPU_COUNT)return false;
 struct guest_apic *apic=firmware_lapic(id);
 uint8_t vector=0;
 return apic->nmi_pending||guest_apic_select(apic,&vector);
}
static int nested_win_l2_interrupt(unsigned id,uint32_t pin,uint64_t block,
                                   uint64_t rflags,uint64_t *entry_event,
                                   bool *halted,bool *want_window){
 *want_window=false;
 if(!win_irq_active()||id>=FW_CPU_COUNT)return 0;
 struct guest_apic *apic=firmware_lapic(id);
 win_pmu_interrupt(id?&firmware_vm.aps[id-1].execution.native:&firmware_vm.bsp.native,apic);
 uint64_t now;
 if(!linux_lapic_poll(id,&now))return -1;
 if(apic->nmi_pending&&!(pin&8)){
  if(guest_apic_nmi_ready(block,*entry_event)){
   *entry_event=UINT32_C(0x80000202);
   *halted=false;
   return 1;
  }
 }
 if(pin&1)return 0;
 uint8_t vector=0;
 bool pending=guest_apic_select(apic,&vector);
 if(*halted){
  if(!pending||!(rflags&0x200))return 2;
  *halted=false;
 }
 if(!pending)return 0;
 if(!(*entry_event&(1u<<31))&&(rflags&0x200)&&!(block&3)){
  *entry_event=0x80000000u|vector;
  return 1;
 }
 if(!(rflags&0x200)||(block&3))*want_window=true;
 return 0;
}
/* The selected event remains pending until the VMCS02 write succeeds. */
static bool nested_win_l2_stage(unsigned id,uint64_t event){
 if(!nested_lapic_transfer(firmware_lapic(id),event,0,pic_write))return false;
 if(!id&&(event&0x700)==0){firmware_vm.interrupts.staged++;firmware_vm.interrupts.accepted++;}
 return true;
}

#endif
static bool firmware_icr(const struct fmm_memory *m,const struct fat_exit *e){
 static const unsigned indices[]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 struct guest_mmio_mov mov;
 if(!firmware_apic_mov(m,e,firmware_vm.bsp.native.gpr,&mov))return false;
 bool high=e->physical==0xfee00310;
 uint32_t value=mov.store_value;
 if(mov.write&&!high){
  unsigned shorthand=(value>>18)&3,delivery=(value>>8)&7;
  if((!delivery||delivery==4)&&firmware_vm.smp.handoff){
   if(!firmware_lapic_ipi(0,firmware_vm.smp.icr_high,value))return false;
  }else{
   unsigned dest=firmware_vm.smp.icr_high>>24;
   if((value&~UINT32_C(0xcc7ff))||(delivery!=5&&delivery!=6)||
      (delivery==5&&(value&255))||
      (shorthand!=3&&(shorthand||!dest||dest>=FW_CPU_COUNT)))return false;
   for(unsigned id=1;id<FW_CPU_COUNT;id++){
    if(shorthand!=3&&id!=dest)continue;
    firmware_vm.selected_ap=id;
    bool ok=true;
    if(delivery==5){
     if(!(value&0x8000)||(value&0x4000))ok=firmware_ap_init();
    }else if(firmware_ap.initialized){
     uint32_t vector=value&255;
     ok=FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page);
     if(ok){
      ok=wr(0x0802,vector<<8)&&wr(0x6808,vector<<12)&&wr(0x681e,0);
      if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
      if(ok){firmware_ap.initialized=false;firmware_ap.runnable=true;}
     }
    }
    firmware_vm.selected_ap=1;
    if(!ok)return false;
   }
  }
 }
 if((e->rflags&0x10000)&&!wr(0x6820,e->rflags&~UINT64_C(0x10000)))return false;
 if(!mov.write){
  uint32_t loaded=high?firmware_vm.smp.icr_high:firmware_vm.smp.icr_low;
  if(mov.reg==4){if(!wr(0x681c,loaded))return false;}
  else firmware_vm.bsp.native.gpr[indices[mov.reg]]=loaded;
 }else if(high)firmware_vm.smp.icr_high=value&0xff000000;
 else firmware_vm.smp.icr_low=value;
 return wr(0x681e,mov.next_rip);
}

static void firmware_cpu_identity(uint32_t leaf,uint32_t sub,unsigned id,struct fcp_result *r){
#if defined(SYLE_RUNTIME_SMP) || defined(SYLE_WINDOWS_GUEST)
 /* All vCPUs read one continuous 10 MHz clock, including while parked. */
 if(leaf==0x80000007)r->d|=1u<<8;
 if(leaf==0x0b){
  unsigned shift=FW_CPU_COUNT>1?32-__builtin_clz(FW_CPU_COUNT-1):0;
  *r=(struct fcp_result){.c=sub&255,.d=id};
  if(!sub)*r=(struct fcp_result){0,1,0x100,id};
  if(sub==1)*r=(struct fcp_result){shift,FW_CPU_COUNT,0x201,id};
  return;
 }
#else
 (void)sub;
#endif
 /* The LAPIC bus is 100 MHz. CPUID.15H describes a 10 MHz TSC
  * derived from that crystal, shared by the virtual CPUs. */
 if(leaf==0x15||(leaf>0x15&&leaf<0x80000000u)||leaf>0x80000008u){
  *r=(struct fcp_result){10,1,100000000,0};
 }
 if(leaf==1){
  r->b=(r->b&0xffff)|((unsigned)FW_CPU_COUNT<<16)|(id<<24);
  r->d|=1u<<28;
 }
}
static bool firmware_ap_mmio(void){
 static const unsigned indices[]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 struct fat_exit e={.reason=48,.rip=firmware_ap.last_rip,.qualification=firmware_ap.last_qual};
 struct fmm_memory m={.memory=&firmware_vm.memory,.ap_startup_cache_state=true,.advanced_ept_info=!!(host_pool.bsp.host.caps.ept&(UINT64_C(1)<<22))};
 uint64_t ar,cs,vector,event;
 if(!rd(0x2400,&e.physical)||!rd(0x640a,&e.linear)||!rd(0x681c,&e.rsp)||
    !rd(0x6820,&e.rflags)||!rd(0x4824,&e.blocking)||!rd(0x6822,&e.pending_debug)||
    !rd(0x681a,&e.dr7)||!rd(0x4016,&event)||!rd(0x4408,&vector)||
    !rd(0x680c,&e.ds_base)||!rd(0x6806,&e.es_base)||!rd(0x680a,&e.ss_base)||
    !rd(0x6800,&m.cr0)||!rd(0x6802,&m.cr3)||!rd(0x6804,&m.cr4)||!rd(0x2806,&m.efer)||
    !rd(0x6808,&m.cs_base)||!rd(0x4816,&ar)||!rd(0x0802,&cs))return false;
 m.cs_ar=ar;m.cs_selector=cs;e.vectoring=vector&0x80000000;e.entry_event=event;
 firmware_ap.last_operand=e.physical;
#ifdef SYLE_FIRMWARE_PERSISTENT
 if(pci_pt_address(e.physical,false))return pci_pt_cpu_mmio(&m,&e,firmware_ap.execution.native.gpr,firmware_vm.selected_ap);
#endif
#ifdef SYLE_WINDOWS_GUEST
 if((e.physical&~UINT64_C(4095))==0xfec00000&&win_irq_active())
  return win_irq_mmio(&m,&e,0xfec00000,firmware_ap.execution.native.gpr);
#endif
 if((e.physical&~UINT64_C(4095))==0xfed00000)return firmware_hpet_mmio(&m,&e,firmware_ap.execution.native.gpr);
 struct guest_mmio_mov mov;
 if(!firmware_apic_mov(&m,&e,firmware_ap.execution.native.gpr,&mov))return false;
 uint32_t offset=e.physical-0xfee00000,value=mov.store_value;
 firmware_ap.mmio_value=value;
 struct guest_apic_effect effect={0};
 if(!mov.write&&offset==0x20)value=firmware_vm.selected_ap<<24;
 /* The AP has no wired LINT pins in this topology. The legacy PIC is
  * connected exclusively to BSP LINT0. Preserve the programmed LVTs. */
 else if(firmware_vm.smp.handoff){
  if(offset==0x310){
   if(mov.write)firmware_ap.execution.lapic.icr=((uint64_t)(value&0xff000000)<<32)|(uint32_t)firmware_ap.execution.lapic.icr;
   else value=firmware_ap.execution.lapic.icr>>32;
  }else if(offset==0x300){
   if(mov.write){
    if(!firmware_lapic_ipi(firmware_vm.selected_ap,firmware_ap.execution.lapic.icr>>32,value))return false;
    firmware_ap.execution.lapic.icr=(firmware_ap.execution.lapic.icr&~UINT64_C(0xffffffff))|value;
   }else value=(uint32_t)firmware_ap.execution.lapic.icr;
  }else if(!linux_lapic_register(firmware_vm.selected_ap,offset,mov.write,&value))return false;
 }
 else if(mov.write&&offset==0x350&&value==0x700)firmware_ap.execution.lapic.lvt[3]=value;
 else if(mov.write&&offset==0x360&&value==0x400)firmware_ap.execution.lapic.lvt[4]=value;
 else if(mov.write&&offset==0xf0&&!(value&~0x1ffu))firmware_ap.execution.lapic.irq.svr=value|15;
 else if(offset==0x320||offset==0x380||offset==0x390||offset==0x3e0){
  if(ft100_mmio_access(&firmware_ap.timer,firmware_vm.bsp.firmware_apic.epoch,firmware_vm.bsp.firmware_apic.reference,
                       !!(firmware_ap.execution.lapic.irq.svr&0x100),offset,4,mov.write,&value)!=FT100_OK)return false;
 }else if((mov.write&&offset==0x300)||
         !guest_apic_mmio(&firmware_ap.execution.lapic,offset,4,mov.write,&value,0,&effect))return false;
 if((e.rflags&0x10000)&&!wr(0x6820,e.rflags&~UINT64_C(0x10000)))return false;
 if(!mov.write){
  if(mov.reg==4){if(!wr(0x681c,value))return false;}
  else firmware_ap.execution.native.gpr[indices[mov.reg]]=value;
 }
 return wr(0x681e,mov.next_rip);
}
static bool ap_reference(struct lhc_sample *s){
 return safe()&&clock_source.sample(clock_source.ctx,s)&&s->cpu==clock_source.properties.cpu&&
        s->epoch==firmware_vm.bsp.firmware_apic.epoch&&s->tsc>=firmware_vm.bsp.firmware_apic.reference&&
        s->tsc-firmware_vm.bsp.firmware_apic.reference<=clock_source.max_gap;
}
static bool ap_cache_sample(void *unused){
 (void)unused;struct lhc_sample sample;return ap_reference(&sample);
}
/* Real-mode PAUSE uses the same retirement/failure state as protected mode.
 * The scheduler can run another vCPU after the instruction is committed. */
static bool firmware_ap_real_pause(uint64_t rip,unsigned len){
 return fpa_real_handle(&firmware_ap.execution.pause,&firmware_vm.memory,true,
                        rip,len,0,pause_read,pic_write)==FAT_COMMITTED;
}

/* Faulting MSR instructions resume at their original RIP. */
static bool firmware_ap_msr_gp(void){
 struct vcpu_gp_event *event_state=&firmware_ap.execution.gp;
 uint64_t event,flags;
 if(event_state->busy){event_state->failed=true;return false;}
 if(event_state->failed||event_state->pending||!firmware_vm.smp.handoff||!firmware_ap.execution.mode.ia32e||
    !rd(0x4016,&event)||event||!rd(0x6820,&flags))return false;
 return vcpu_gp_stage(event_state,flags,0,pic_write);
}
/* Called only after the AP's successful entry and host restoration are proven. */
static bool firmware_ap_gp_complete(void){
 struct vm_exit_receipt receipt;
 if(!vm_exit_receipt_read(&firmware_ap.execution.exit,firmware_vm.selected_ap,firmware_ap.page,&receipt))return false;
 return vcpu_gp_complete(&firmware_ap.execution.gp,true,receipt.vectoring,receipt.interruption,0,pic_write);
}
/* Read exit-only fields while the failed AP VMCS is still selected.
 * Preparation and switch failures have no current exit to diagnose. */
static bool firmware_ap_failure(const char *step,bool current_exit){
 firmware_ap.failure_step=step;
 firmware_ap.failure_current_exit=current_exit;
 console_sample_quiet=false;observation_deferred=false;
 log_text("FMG.AP_FAILURE step=");log_text(step);log_text(" cpu=");log_hex(firmware_vm.selected_ap);
 if(!current_exit){log_text(" exit_context=unavailable\n");return false;}
 uint64_t reason,info,error,rip;
 if(rd(0x681e,&rip)){log_text(" ap_rip=");log_hex(rip);}
 if(!rd(0x4402,&reason)){log_text(" exit_reason=unreadable\n");return false;}
 log_text(" ap_exit_reason=");log_hex(reason);
 if(reason!=0)return false;
 if(!rd(0x4404,&info)){log_text(" exit_intr_info=unreadable\n");return false;}
 log_text(" exit_intr_info=");log_hex(info);
 if(!(info&(UINT64_C(1)<<31))){log_text(" vector=invalid\n");return false;}
 log_text(" vector=");log_hex(info&255);
 log_text(" event_type=");log_hex((info>>8)&7);
 if(!(info&(1u<<11)))log_text(" error_code=absent\n");
 else if(rd(0x4406,&error)){log_text(" error_code=");log_hex(error);}
 else log_text(" error_code=unreadable\n");
 return false;
}
static bool firmware_ap_timer_exit(void){
 return wr(0x482e,UINT64_C(1)<<(28-host_pool.bsp.host.caps.timer_shift));
}
#ifdef SYLE_WINDOWS_GUEST
static bool firmware_ap_rdpmc_exit(uint64_t len){
 uint64_t *g=firmware_ap.execution.native.gpr;
 const struct cpu_control_state *current=&firmware_ap.execution.mode;

  uint64_t cs,flags;
  if(len!=2||!rd(0x0802,&cs)||!rd(0x6820,&flags))return false;
  enum gpm_instruction_result result=gpm_retire_rdpmc(&firmware_ap.execution.native.pmu,firmware_ap.execution.native.pmu_available,
   g,cs&3,current->cr4,firmware_ap.last_rip,len,flags,true,0,pic_write);
  if(result==GPM_INSTRUCTION_GP)return firmware_ap_msr_gp();
  return result==GPM_INSTRUCTION_COMMITTED;
}
#endif
static bool firmware_ap_cr_exit(uint64_t len,uint64_t q){
 static const unsigned indices[]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 uint64_t *g=firmware_ap.execution.native.gpr;
 struct cpu_control_state *current=&firmware_ap.execution.mode,next;

  unsigned cr=q&15,access=(q>>4)&3,index=(q>>8)&15;
#ifdef SYLE_WINDOWS_GUEST
  if(cr==8&&current->ia32e&&firmware_vm.smp.handoff){
   uint64_t value,cs,flags;
   if((q&~UINT64_C(0xf3f))||access>1||!rd(0x0802,&cs)||(cs&3)||!rd(0x6820,&flags))return false;
   if(!access){
    if(!vcpu_reg_read(g,index,&value)||value>15)return false;
    firmware_ap.execution.lapic.irq.tpr=value<<4;
   }else if(!vcpu_reg_write(g,index,firmware_ap.execution.lapic.irq.tpr>>4))return false;
   return (!(flags&0x10000)||wr(0x6820,flags&~UINT64_C(0x10000)))&&wr(0x681e,firmware_ap.last_rip+len);
  }
#endif
  if((q&~UINT64_C(0xf3f))||access>1||(cr!=0&&cr!=3&&cr!=4))return false;
  enum fcm_register reg=cr==0?FCM_CR0:cr==3?FCM_CR3:FCM_CR4;
  if(access==0){
   uint64_t value;
   if(index==4){if(!rd(0x681c,&value))return false;}
   else value=g[indices[index]];
   firmware_ap.last_operand=value;
   if(!de_mode_write(current,reg,value,&next))return false;
#ifdef SYLE_WINDOWS_GUEST
   if(cr==3&&current->ia32e){
    if(!wr(0x6802,next.cr3))return false;
    current->cr3=next.cr3;
   }else
#endif
   if(!commit_vcpu_mode(current,&next))return false;
  }else{
   uint64_t value=cr==0?current->cr0:cr==3?current->cr3:current->cr4;
   if(index==4){if(!wr(0x681c,value))return false;}
   else g[indices[index]]=value;
  }

 return wr(0x681e,firmware_ap.last_rip+len);
}
static bool firmware_ap_cache_exit(uint64_t len,uint64_t q){
 const uint64_t reason=54;
 const struct cpu_control_state *current=&firmware_ap.execution.mode;

  uint64_t cs,secondary;
  struct vmx_retirement retirement;
  uint8_t bytes[15];
  size_t available=io_instruction_fetch(firmware_ap.last_rip,bytes);
  if(!(current->cr0&1)){
   uint64_t base,limit;
   if(!rd(0x6808,&base)||!rd(0x4802,&limit)||firmware_ap.last_rip>=limit||
      base>FWM_RAM_SIZE-2||firmware_ap.last_rip>FWM_RAM_SIZE-base-2||
      !fwm_read_ram(&firmware_vm.memory,base+firmware_ap.last_rip,bytes,2))return false;
   available=2;
  }
  bool attempted=false;
  if(!rd(0x0802,&cs)||!rd(0x401e,&secondary)||!(secondary&64)||!fwb_cache_allowed()||
     !vmx_capture_quiet_retirement(&retirement,0,cache_read))return false;
  return fwb_apply_retire(&firmware_ap.execution.cache,reason,q,firmware_ap.last_rip,len,cs&3,
                   bytes,available,&retirement,true,true,&attempted,ap_cache_sample,cache_maintain,pic_write);

}
static bool firmware_ap_debug_exit(uint64_t len,uint64_t q){
 static const unsigned indices[]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 uint64_t *g=firmware_ap.execution.native.gpr;
 const struct cpu_control_state *current=&firmware_ap.execution.mode;

  struct fcmd_gate gate;
  uint64_t flags,cs,event,vector,blocking,regs[16];
  uint8_t bytes[15];
  size_t count=io_instruction_fetch(firmware_ap.last_rip,bytes);
  if(!de_gate(&gate)||!rd(0x0802,&cs)||(cs&3)||!current->ia32e||
     !rd(0x4016,&event)||event||!rd(0x4408,&vector)||(vector&0x80000000)||
     !rd(0x4824,&blocking)||(blocking&~UINT64_C(8))||!rd(0x6820,&flags)||!rd(0x681c,&regs[4]))return false;
  for(unsigned i=0;i<16;i++)if(i!=4)regs[i]=g[indices[i]];
  if(!fbd_apply(&firmware_ap.execution.debug,regs,firmware_ap.last_rip,flags,q,len,bytes,count,0,irq_write))return false;
  for(unsigned i=0;i<16;i++)if(i!=4)g[indices[i]]=regs[i];
  return true;

}
static bool firmware_ap_halt_exit(uint64_t len){

  uint64_t flags,block;
  if(len!=1||!rd(0x6820,&flags)||!rd(0x4824,&block)||(block&~UINT64_C(0xb))||(block&3)==3||
     ((block&3)&&!wr(0x4824,block&~UINT64_C(3))))return false;
  firmware_ap.halt_if=(flags&512)!=0;
  firmware_ap.runnable=false;

 return wr(0x681e,firmware_ap.last_rip+len);
}
static bool firmware_ap_pause_exit(uint64_t len){
 const struct cpu_control_state *current=&firmware_ap.execution.mode;

#ifdef SYLE_TRACE_L1_LATENCY
  if(l1_latency[firmware_vm.selected_ap].active)l1_latency[firmware_vm.selected_ap].pauses++;
#endif
  struct fpa_trace trace={0};
  bool real=!(current->cr0&1);
  bool ok=real?firmware_ap_real_pause(firmware_ap.last_rip,(unsigned)len):
   fpa_handle(&firmware_ap.execution.pause,&firmware_vm.memory,true,0,pause_read,pic_write,&trace)==FAT_COMMITTED;
#ifdef SYLE_WINDOWS_GUEST
  /* Give the lock owner a bounded head start on repeated PAUSE at one RIP.
   * Interrupt and device state remain pending for the next slot. */
  if(ok&&firmware_vm.smp.handoff){
   if(firmware_ap.spin_rip==firmware_ap.last_rip)
    firmware_ap.spin_retry=firmware_vm.bsp.firmware_apic.reference+500; /* 50 us at 10 MHz */
   firmware_ap.spin_rip=firmware_ap.last_rip;
  }
#endif
#ifdef SYLE_RUNTIME_SMP
  /* A startup lock or CPU-online barrier needs a different vCPU to run. */
  if(ok&&firmware_vm.smp.handoff&&FW_CPU_COUNT>8&&(real||!(trace.flags&0x200)))
   firmware_ap.pause_until=firmware_vm.bsp.firmware_apic.reference+(real?3000u:1000u);
#endif
  return ok;

}
static bool firmware_ap_instruction_read(void *ctx,uint32_t field,uint64_t *value){
 (void)ctx;return rd(field,value);
}
static bool firmware_ap_instruction_gp(void *ctx){(void)ctx;return firmware_ap_msr_gp();}
static struct cpu_instruction firmware_ap_instruction(uint64_t len){
 return (struct cpu_instruction){firmware_ap.execution.native.gpr,firmware_ap.last_rip,len,
  firmware_ap.last_qual,firmware_ap.last_reason,firmware_ap.execution.mode.cr4};
}
static const struct cpu_instruction_io firmware_ap_instruction_io={0,firmware_ap_instruction_read,pic_write,firmware_ap_instruction_gp};
static bool firmware_ap_cpuid_query(void *ctx,uint32_t leaf,uint32_t sub,struct cpu_cpuid_result *out){
 (void)ctx;struct fcp_result r;
 if(!fcats_query(&cpu,tsc_source_ready(),leaf,sub,&r))return false;
#ifdef SYLE_TRACE_L1_LATENCY
 if(!l1_latency_cpuid(firmware_vm.selected_ap,leaf,sub,&r))
#endif
 firmware_cpu_identity(leaf,sub,firmware_vm.selected_ap,&r);
#ifdef SYLE_NESTED_VMX
 if(firmware_vm.nested_enabled&&leaf==1)r.c|=1u<<5;
#endif
#ifdef SYLE_WINDOWS_GUEST
 win_report_cpu_identity(&win_identity,leaf,&r);
 win_xstate_cpuid(leaf,sub,firmware_ap.execution.native.extra_cr4,firmware_ap.execution.mode.cr4,&r);
 if(leaf==10&&firmware_ap.execution.native.pmu_available)r=(struct fcp_result){GPM_CPUID_EAX,GPM_CPUID_EBX,0,0};
#endif
 *out=(struct cpu_cpuid_result){r.a,r.b,r.c,r.d};return true;
}
static bool firmware_ap_tsc_sample(void *ctx,uint64_t *value){
 (void)ctx;struct lhc_sample sample;if(!ap_reference(&sample))return false;*value=sample.tsc;return true;
}
static bool firmware_ap_tsc_exit(const struct cpu_instruction *i){
 const struct cpu_tsc_binding binding={firmware_vm.tsc.origin,
#ifdef SYLE_WINDOWS_GUEST
 &firmware_ap.tsc_adjustment,
#else
 0,
#endif
 firmware_ap_tsc_sample};
 return cpu_instruction_tsc(i,&firmware_ap_instruction_io,&binding);
}
#ifdef SYLE_WINDOWS_GUEST
static enum cpu_msr_model_result firmware_ap_msr_model(void *ctx,uint32_t msr,bool write,uint64_t *operand){
 (void)ctx;
 enum gpm_result pmu=gpm_guest_msr(&firmware_ap.execution.native.pmu,firmware_ap.execution.native.pmu_available,msr,write,operand);
 enum win_msr_result modeled=pmu==GPM_UNKNOWN?win_model_msr(&firmware_ap.win_msrs,msr,write,operand):
  pmu==GPM_OK?WIN_MSR_VALID:WIN_MSR_INVALID;
 if(msr==0x277){
  if(write&&!win_types(*operand,true))return CPU_MSR_GP;
  if(write?!wr(0x2804,*operand):!rd(0x2804,operand))return CPU_MSR_FAILED;
  modeled=WIN_MSR_VALID;
 }
 return modeled==WIN_MSR_INVALID?CPU_MSR_GP:modeled==WIN_MSR_VALID?CPU_MSR_VALID:CPU_MSR_UNKNOWN;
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
static bool firmware_ap_msr_exit(const struct cpu_instruction *i){
 firmware_ap.last_operand=(uint32_t)i->gpr[2];
 const struct cpu_msr_binding binding={
  .extended=firmware_ap.execution.mode.ia32e&&firmware_vm.smp.handoff,
  .efer=firmware_ap.execution.mode.efer,.apic_base=UINT64_C(0xfee00800),
#ifdef SYLE_WINDOWS_GUEST
  .model=firmware_ap_msr_model,
#endif
  .extended_supported=firmware_ap_extended_supported,.extended_access=firmware_ap_extended_msr,
  .microcode=firmware_ap_microcode,.platform_id=firmware_ap_platform_id,.write_efer=firmware_ap_write_efer};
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
static bool firmware_ap_pio_poll(void *ctx){(void)ctx;return disk_tick(&firmware_vm);}
static bool firmware_ap_disk_port(void *ctx,unsigned port){(void)ctx;return disk_port(&firmware_vm,port);}
#ifdef SYLE_FIRMWARE_PERSISTENT
static bool firmware_ap_passthrough_port(void *ctx,unsigned port){(void)ctx;return pci_pt_address(port,true);}
#endif
static bool firmware_ap_pio_device(void *ctx,enum vm_pio_device device,const struct vm_pio_request *r){
 (void)ctx;
 uint64_t *g=r->instruction->gpr,ip=r->instruction->rip,q=r->instruction->qualification,len=r->instruction->length;
 switch(device){
#ifdef SYLE_WINDOWS_GUEST
 case VM_PIO_RESET:return persistent_cpu_reset(&firmware_vm,g,ip,q,len);
 case VM_PIO_PS2:return win_ps2_io(g,ip,q,len);
 case VM_PIO_PIT2:return disk_cpu_pit2_io(&firmware_vm,g,ip,q,len);
 case VM_PIO_RTC:return firmware_cmos_port(g,r->port,ip,q,len,r->cs,r->flags,r->blocking,r->pending,0,false);
#endif
 case VM_PIO_UART_STRING:return disk_uart_outs(&firmware_vm,g,ip,q,len);
 case VM_PIO_UART:return disk_uart_io(&firmware_vm,g,ip,q,len);
 case VM_PIO_IMCR:return linux_imcr_io(g,ip,q,len);
 case VM_PIO_POST:return lp80_io(&firmware_vm.devices.state->post,g,ip,0,30,q,len,0,irq_write);
 case VM_PIO_PIC:return lpd_ports(&firmware_vm.devices.state->legacy,g,ip,q,len,r->flags,0,irq_write);
#ifdef SYLE_FIRMWARE_PERSISTENT
 case VM_PIO_PASSTHROUGH:return pci_pt_cpu_io(g,ip,q,len);
 case VM_PIO_PASSTHROUGH_CONFIG:return pci_pt_cpu_config((firmware_vm.devices.state->pci.pci.address>>11)&31u,g,ip,q,len);
#endif
 case VM_PIO_CONFIG_PROBE:return persistent_cpu_config_probe(&firmware_vm,g,ip,q,len);
 case VM_PIO_DISK:return disk_cpu_io(&firmware_vm,g,ip,q,len,false);
 case VM_PIO_DISK_CONFIG:return disk_cpu_io(&firmware_vm,g,ip,q,len,true);
 case VM_PIO_CONSOLE_CONFIG:return console_cpu_config(g,ip,q,len);
 case VM_PIO_PCI_PM:{
  bool ok=fpp_io(&firmware_vm.devices.state->pci,g,ip,0,q,len,firmware_vm.bsp.firmware_apic.epoch,firmware_vm.bsp.firmware_apic.reference,r->bytes,r->count,true,0,pic_write);
#ifdef SYLE_WINDOWS_GUEST
  if(ok&&q==0xb0040009)win_first_exit(&firmware_ap.pm1_read_seen,"WIN.AP_PM1_READ cpu=",firmware_vm.selected_ap);
#endif
  return ok;
 }
 default:return false;
 }
}
static bool firmware_ap_pio_exit(const struct cpu_instruction *i){
 static const struct vm_pio_pci_route pci_routes[]={
  {0x80001800,VM_PIO_DISK_CONFIG},{0x80003800,VM_PIO_CONSOLE_CONFIG},
#ifdef SYLE_FIRMWARE_PERSISTENT
  {0x80001000,VM_PIO_PASSTHROUGH_CONFIG},{0x80002000,VM_PIO_PASSTHROUGH_CONFIG},
  {0x80002800,VM_PIO_PASSTHROUGH_CONFIG},{0x80003000,VM_PIO_PASSTHROUGH_CONFIG},
  {0x80004000,VM_PIO_PASSTHROUGH_CONFIG},{0x80004800,VM_PIO_PASSTHROUGH_CONFIG},
  {0x80005000,VM_PIO_PASSTHROUGH_CONFIG},{0x80005800,VM_PIO_PASSTHROUGH_CONFIG},
  {0x80006000,VM_PIO_PASSTHROUGH_CONFIG},{0x80006800,VM_PIO_PASSTHROUGH_CONFIG},
  {0x80007000,VM_PIO_PASSTHROUGH_CONFIG},{0x80007800,VM_PIO_PASSTHROUGH_CONFIG},
  {0x80008000,VM_PIO_PASSTHROUGH_CONFIG},{0x80008800,VM_PIO_PASSTHROUGH_CONFIG},
  {0x80009000,VM_PIO_PASSTHROUGH_CONFIG},{0x80009800,VM_PIO_PASSTHROUGH_CONFIG},
  {0x8000a000,VM_PIO_PASSTHROUGH_CONFIG},{0x8000f800,VM_PIO_PASSTHROUGH_CONFIG},
#endif
 };
 const struct vm_pio_binding binding={
#ifdef SYLE_WINDOWS_GUEST
 .reset=true,.ps2=true,.pit2=true,.rtc=true,
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
 .passthrough=true,.passthrough_port=firmware_ap_passthrough_port,
#endif
 .legacy_pic=firmware_vm.bsp.legacy_pic.active,.pci_address=firmware_vm.devices.state->pci.pci.address,
 .pci_routes=pci_routes,.pci_route_count=sizeof(pci_routes)/sizeof(pci_routes[0]),
 .fetch=firmware_ap_pio_fetch,.scalar=firmware_ap_pio_scalar,.poll=firmware_ap_pio_poll,
 .disk_port=firmware_ap_disk_port,.device=firmware_ap_pio_device};
 return vm_pio_route(i,&firmware_ap_instruction_io,&binding);
}
static bool firmware_ap_route_prepare(const char **step,struct cpu_instruction *instruction){
 uint64_t len;
 if(!rd(0x440c,&len)){*step="dispatch.read_length";return false;}
 if(!len||len>15){*step="dispatch.invalid_length";return false;}
 *instruction=firmware_ap_instruction(len);
 return true;
}
static bool firmware_ap_timer_route(const char **step){
 (void)step;
 return firmware_ap_timer_exit();
}
static bool firmware_ap_mmio_route(const char **step){
 (void)step;
 return firmware_ap_mmio();
}
static bool firmware_ap_exception_route(const char **step){
 (void)step;
#ifdef SYLE_DEBUG_L1_PF
 if(firmware_ap.execution.debug_pf.armed)
  return debug_pf_exit(firmware_vm.selected_ap,&firmware_ap.execution,firmware_ap.last_qual);
#endif
 struct cpu_instruction instruction;
 if(!firmware_ap_route_prepare(step,&instruction))return false;
 *step="dispatch.unhandled_exit";return false;
}
static bool firmware_ap_cr_route(const char **step){
 struct cpu_instruction instruction;
 if(!firmware_ap_route_prepare(step,&instruction))return false;
 (void)instruction;
 return firmware_ap_cr_exit(instruction.length,firmware_ap.last_qual);
}
static bool firmware_ap_wbinvd_route(const char **step){
 struct cpu_instruction instruction;
 if(!firmware_ap_route_prepare(step,&instruction))return false;
 (void)instruction;
 return firmware_ap_cache_exit(instruction.length,firmware_ap.last_qual);
}
static bool firmware_ap_dr_route(const char **step){
 struct cpu_instruction instruction;
 if(!firmware_ap_route_prepare(step,&instruction))return false;
 (void)instruction;
 return firmware_ap_debug_exit(instruction.length,firmware_ap.last_qual);
}
static bool firmware_ap_halt_route(const char **step){
 struct cpu_instruction instruction;
 if(!firmware_ap_route_prepare(step,&instruction))return false;
 (void)instruction;
 return firmware_ap_halt_exit(instruction.length);
}
static bool firmware_ap_pause_route(const char **step){
 struct cpu_instruction instruction;
 if(!firmware_ap_route_prepare(step,&instruction))return false;
 (void)instruction;
 return firmware_ap_pause_exit(instruction.length);
}
static bool firmware_ap_io_route(const char **step){
 struct cpu_instruction instruction;
 if(!firmware_ap_route_prepare(step,&instruction))return false;
 (void)instruction;
 if(!firmware_vm.smp.handoff){*step="dispatch.unhandled_exit";return false;}
 return firmware_ap_pio_exit(&instruction);
}
static bool firmware_ap_cpuid_route(const char **step){
 struct cpu_instruction instruction;
 if(!firmware_ap_route_prepare(step,&instruction))return false;
 (void)instruction;
 return cpu_instruction_cpuid(&instruction,&firmware_ap_instruction_io,firmware_ap_cpuid_query);
}
static bool firmware_ap_rdtsc_route(const char **step){
 struct cpu_instruction instruction;
 if(!firmware_ap_route_prepare(step,&instruction))return false;
 (void)instruction;
 if(!ftsc_handles(&firmware_vm.tsc,firmware_ap.last_reason,(uint32_t)firmware_ap.execution.native.gpr[2]))return false;
 return firmware_ap_tsc_exit(&instruction);
}
static bool firmware_ap_msr_route(const char **step){
 struct cpu_instruction instruction;
 if(!firmware_ap_route_prepare(step,&instruction))return false;
 (void)instruction;
#ifdef SYLE_NESTED_VMX
 if(firmware_vm.nested_enabled&&firmware_ap.last_reason==31&&nested_msr_supported(firmware_ap.execution.native.gpr[2]))
  return firmware_ap_nested_exit(&instruction);
#endif
 if(ftsc_handles(&firmware_vm.tsc,firmware_ap.last_reason,(uint32_t)firmware_ap.execution.native.gpr[2]))
  return firmware_ap_tsc_exit(&instruction);
 return firmware_ap_msr_exit(&instruction);
}
static bool firmware_ap_vmx_route(const char **step){
 struct cpu_instruction instruction;
 if(!firmware_ap_route_prepare(step,&instruction))return false;
 (void)instruction;
#ifdef SYLE_NESTED_VMX
 if(firmware_vm.nested_enabled)return firmware_ap_nested_exit(&instruction);
#endif
 *step="dispatch.unhandled_exit";return false;
}
static bool firmware_ap_invlpg_route(const char **step){
 struct cpu_instruction instruction;
 if(!firmware_ap_route_prepare(step,&instruction))return false;
 (void)instruction;
 if(!firmware_vm.smp.handoff||!firmware_ap.execution.mode.ia32e)return false;
  bool scaled_tsc=false;
#ifdef SYLE_WINDOWS_GUEST
  scaled_tsc=firmware_ap.win_tsc.sequence!=0;
#elif defined(SYLE_RUNTIME_SMP)
  scaled_tsc=firmware_ap.tsc_sequence!=0;
#endif
  return disk_cpu_invlpg(firmware_ap.execution.native.gpr,firmware_ap.last_rip,firmware_ap.last_qual,instruction.length,scaled_tsc);
}
static bool firmware_ap_rdpmc_route(const char **step){
 struct cpu_instruction instruction;
 if(!firmware_ap_route_prepare(step,&instruction))return false;
 (void)instruction;
#ifdef SYLE_WINDOWS_GUEST
 return firmware_ap_rdpmc_exit(instruction.length);
#else
 *step="dispatch.unhandled_exit";return false;
#endif
}
static bool firmware_ap_xsetbv_route(const char **step){
 struct cpu_instruction instruction;
 if(!firmware_ap_route_prepare(step,&instruction))return false;
 (void)instruction;
#ifdef SYLE_WINDOWS_GUEST
 uint64_t *g=firmware_ap.execution.native.gpr,len=instruction.length;
 struct cpu_control_state *current=&firmware_ap.execution.mode;
  uint64_t flags;
  if(len!=3||!(current->cr4&FCM_OSXSAVE)||!rd(0x6820,&flags))return false;
  uint64_t value=((uint64_t)(uint32_t)g[3]<<32)|(uint32_t)g[0];
  if(!fcm_xcr0_write(&firmware_ap.execution.native.guest_xcr0,g[2],value))return firmware_ap_msr_gp();
  return (!(flags&0x10000)||wr(0x6820,flags&~UINT64_C(0x10000)))&&wr(0x681e,firmware_ap.last_rip+len);
#else
 *step="dispatch.unhandled_exit";return false;
#endif
}

static bool linux_clock_read_exit(uint64_t reason){
 uint64_t flags,gpa,q;
 return rd(0x6820,&flags)&&!(flags&0x200)&&
        (reason==16||(reason==48&&rd(0x2400,&gpa)&&gpa==0xfed000f0&&
                      rd(0x6400,&q)&&(q&7)==1));
}
#ifdef SYLE_NESTED_VMX
static bool linux_nested_register_exit(uint64_t reason){
 uint64_t info,flags;
 return (reason==23||reason==25)&&rd(0x440e,&info)&&(info&(1u<<10))&&
        rd(0x6820,&flags)&&!(flags&0x200);
}
#endif
/* Keep the advertised 10 MHz clock, using VMX scaling only while the
 * conversion from the outer hypervisor's reference page is valid. */
#ifdef SYLE_RUNTIME_SMP
static bool firmware_ap_tsc_update(void){
 const uint32_t offset_bit=1u<<3,exit_bit=1u<<12,scale_bit=1u<<25;
 uint32_t seq=0;
#ifdef SYLE_RUNTIME_PARALLEL
 const unsigned owner=fmp_owner(firmware_vm.selected_ap);
 if(!owner||host_pool.aps[owner-1].tsc_uncertainty<=16384)
#endif
 if(firmware_vm.smp.handoff&&firmware_ap.execution.mode.ia32e&&FW_CPU_COUNT>8&&
    !(host_pool.bsp.host.caps.primary&exit_bit)&&(host_pool.bsp.host.caps.primary&((uint64_t)offset_bit<<32))&&
    (host_pool.bsp.host.caps.secondary&((uint64_t)scale_bit<<32))&&host_pool.reference_clock.vmx_multiplier&&
    m2_hv_ref_sequence_valid(host_pool.reference_clock.verified_sequence))
  seq=host_pool.reference_clock.verified_sequence;
 if(seq==firmware_ap.tsc_sequence)return true;
 uint64_t primary,secondary;
 if(!rd(0x4002,&primary)||!rd(0x401e,&secondary))return false;
#ifdef SYLE_RUNTIME_PARALLEL
 /* Ordinary EPT guest, VPID disabled. Guest INVLPG may execute locally
  * when the VMX controls allow it. EPT mutations keep their shootdowns. */
 if(FW_CPU_COUNT>32&&!(host_pool.bsp.host.caps.primary&(1u<<9)))primary&=~(UINT64_C(1)<<9);
#endif
 if(seq){
  if(!wr(0x2032,host_pool.reference_clock.vmx_multiplier)||!wr(0x2010,host_pool.reference_clock.vmx_offset-firmware_vm.tsc.origin)||
     !wr(0x4002,(primary&~exit_bit)|offset_bit)||!wr(0x401e,secondary|scale_bit))return false;
 }else if(!wr(0x4002,(primary&~offset_bit)|exit_bit)||!wr(0x401e,secondary&~scale_bit))return false;
 firmware_ap.tsc_sequence=seq;
 return true;
}
#endif
static bool firmware_ap_prepare_entry(unsigned *vector){
 *vector=0;
 if(!firmware_vcpu_entry_events_valid(&firmware_ap.execution))return firmware_ap_failure("prepare.event_owner",false);
 if(!vcpu_gp_entry(&firmware_ap.execution.gp,0,firmware_exception_read))return firmware_ap_failure("prepare.gp",false);
 #ifdef SYLE_DEBUG_L1_PF
 if(!debug_pf_control(&firmware_ap.execution)||
    !vcpu_debug_pf_entry(&firmware_ap.execution.debug_pf,0,firmware_exception_read))return firmware_ap_failure("prepare.debug_pf",false);
 if(!firmware_ap.execution.debug_pf.pending)
#endif
 if(!firmware_ap.execution.gp.pending&&firmware_vm.smp.handoff&&!linux_lapic_before(firmware_vm.selected_ap,vector))return firmware_ap_failure("prepare.lapic_before",false);
 if(!firmware_vcpu_entry_events_valid(&firmware_ap.execution))return firmware_ap_failure("prepare.event_owner",false);
 unsigned shift=20;
#ifdef SYLE_WINDOWS_GUEST
 bool eligible=firmware_ap.execution.mode.ia32e;
 if(eligible&&win_irq_active()&&!win_enable_paging(&firmware_ap.execution.native_paging))return firmware_ap_failure("prepare.enable_paging",false);
#ifdef SYLE_HOST_PARALLEL
 unsigned owner=fmp_owner(firmware_vm.selected_ap);
 eligible=eligible&&(!owner||host_pool.aps[owner-1].tsc_uncertainty<=16384);
#endif
 if(!win_tsc_update(&firmware_ap.win_tsc,firmware_ap.tsc_adjustment,eligible))return firmware_ap_failure("prepare.update_tsc",false);
 if(firmware_vm.interrupts.native_pause)shift=17;
#endif
#ifdef SYLE_RUNTIME_SMP
 if(FW_CPU_COUNT>8)shift=17;
#endif
 uint64_t ticks=(UINT64_C(1)<<shift)>>host_pool.bsp.host.caps.timer_shift;
 return !firmware_vm.smp.handoff||wr(0x482e,ticks?ticks:1)||firmware_ap_failure("prepare.timer",false);
}
static bool firmware_ap_collect_exit(enum lvs_result run,unsigned vector){
 if(firmware_ap.execution.state.host_dirty||!safe())fatal();
 if(run!=LVS_EXIT||firmware_ap.execution.native.entry_status!=1){
  log_text("FMG.AP_RUN result=");log_hex(run);log_text(" entry_status=");log_hex(firmware_ap.execution.native.entry_status);
  return firmware_ap_failure("collect.run",false);
 }
 const struct vm_exit_info *info=&firmware_ap.execution.exit;
 struct vm_exit_receipt receipt;
 if(!vm_exit_receipt_read(info,firmware_vm.selected_ap,firmware_ap.page,&receipt)||receipt.reason>>16)
  return firmware_ap_failure("collect.exit_snapshot",true);
 switch(receipt.reason){
  case 0:case 14:case 28:case 29:case 30:case 48:case 54:
   if(!(info->valid&CPU_EXIT_QUALIFICATION))return firmware_ap_failure("collect.qualification",true);
   break;
 }
 firmware_ap.last_reason=receipt.reason;
 firmware_ap.last_qual=info->qualification;
 firmware_ap.last_rip=info->rip;
#ifdef SYLE_DEBUG_L1_PF
 if(firmware_ap.execution.debug_pf.pending){
  if(!vcpu_debug_pf_complete(&firmware_ap.execution.debug_pf,true,receipt.vectoring,0,pic_write))
   return firmware_ap_failure("collect.debug_pf",true);
 }
#endif
 if(firmware_ap.execution.gp.pending&&!firmware_ap_gp_complete())
  return firmware_ap_failure("collect.gp_receipt",true);
 if(vector&&!linux_lapic_after(firmware_vm.selected_ap,vector,receipt.reason,receipt.vectoring,true))
  return firmware_ap_failure("collect.lapic_receipt",true);
#ifdef SYLE_WINDOWS_GUEST
 /* Accept the injected vector before sampling priority changes made by its handler. */
 if(firmware_ap.execution.native_paging&&!win_sync_paging(&firmware_ap.execution.mode))
  return firmware_ap_failure("collect.sync_paging",true);
 if(firmware_ap.execution.tpr.value)firmware_ap.execution.lapic.irq.tpr=*firmware_ap.execution.tpr.value;
#endif
 return true;
}
static enum vm_exit_action firmware_ap_dispatch_cb(void *ctx,const struct vm_exit_info *info,bool (*handler)(const char **)){
 if(ctx!=&firmware_vm||!info||!info->cpu_id||info->cpu_id>=FW_CPU_COUNT||
    info->cpu_id!=firmware_vm.selected_ap||info->reason!=firmware_ap.last_reason)return VM_EXIT_FAULT;
 const char *step="dispatch.exit_handler";
 if(handler&&handler(&step))return VM_EXIT_CONTINUE;
 (void)firmware_ap_failure(step,true);
 return VM_EXIT_FAULT;
}
static bool firmware_ap_dispatch_entry(void){
 firmware_ap.entries++;
 firmware_ap.execution.native.resume=1;
#ifdef SYLE_NESTED_VMX
 if(firmware_vm.nested_enabled)firmware_vm.nested_current=&firmware_vm.nested[firmware_vm.selected_ap];
#endif
#ifdef SYLE_WINDOWS_GUEST
 uint64_t start=win_profile_start(firmware_ap.last_reason);
#endif
 struct vm_exit_info info=firmware_ap.execution.exit;
 if(!(info.valid&CPU_EXIT_BASIC)||info.cpu_id!=firmware_vm.selected_ap||info.reason!=firmware_ap.last_reason)
  return firmware_ap_failure("dispatch.snapshot",true);
 info.owner_cpu=0;
 bool ok=syle_vm_ctx_dispatch_exit(firmware_vm.vm_handle,&info)==VM_EXIT_CONTINUE;
#ifdef SYLE_WINDOWS_GUEST
 win_profile_end(firmware_ap.last_reason,start);
#endif
#ifdef SYLE_NESTED_VMX
 firmware_vm.nested_current=firmware_vm.nested;
#endif
 return ok||firmware_ap_failure("dispatch.vm_router",true);
}
struct firmware_ap_continuation {
 bool collected;
 unsigned vector;
#ifdef SYLE_WINDOWS_GUEST
 uint64_t continuation_start;
#endif
#ifdef SYLE_RUNTIME_SMP
 uint64_t slot_start;
#endif
};
static enum vm_round_outcome firmware_ap_continue(void *context,uint32_t burst){
 struct firmware_ap_continuation *state=context;
#ifdef SYLE_RUNTIME_SMP
  if(!firmware_ap_tsc_update()){firmware_ap_failure("burst.update_tsc",false);return VM_ROUND_FAILED;}
  if(firmware_ap.tsc_sequence)firmware_vm.smp.scaled_ap_slots++;
#endif
  bool ok=(state->collected||firmware_ap_collect_exit(FW_AP_RUN(),state->vector))&&firmware_ap_dispatch_entry();
  state->collected=false;
  state->vector=0;
  if(!ok)return VM_ROUND_FAILED;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
  if(firmware_vm.platform_control.reboot||firmware_vm.devices.state->pci.pm.poweroff)return VM_ROUND_YIELD;
#endif
  if(!firmware_vm.smp.handoff||!firmware_ap.runnable)return VM_ROUND_YIELD;
#ifdef SYLE_NESTED_VMX
  /* A KVM timer callback gets back to L2 through a group of register
   * VMREAD/VMWRITE instructions. Do not run a BSP slot after each one. */
  if(firmware_vm.nested_enabled&&firmware_vm.nested[firmware_vm.selected_ap].vmcs.active&&
     linux_nested_register_exit(firmware_ap.last_reason))return VM_ROUND_CONTINUE;
#endif
#ifdef SYLE_WINDOWS_GUEST
  /* Let the lock owner finish its HPET comparator sequence before serving
   * another AP spin. Recheck its pending interrupts before each entry. */
  bool hpet=firmware_ap.last_reason==48&&(firmware_ap.last_operand>>12)==0xfed00;
  bool high_priority=(firmware_ap.execution.lapic.irq.tpr>=0xd0)&&firmware_ap.last_reason!=40&&
                     firmware_ap.last_reason!=52;
  if(burst<7&&(hpet||high_priority)){
   struct lhc_sample sample;
   if(!ap_reference(&sample)){firmware_ap_failure("burst.clock_sample",true);return VM_ROUND_FAILED;}
   firmware_vm.bsp.firmware_apic.reference=sample.tsc;
   /* Group exits are dispatched serially. Charge only this AP's
    * continuation, starting when its first follow-up entry is ready. */
   if(!state->continuation_start)state->continuation_start=sample.tsc;
   if(sample.tsc-state->continuation_start>=2500)return VM_ROUND_YIELD; /* 250 us */
   if(!firmware_ap_prepare_entry(&state->vector))return VM_ROUND_FAILED;
   return VM_ROUND_CONTINUE;
  }
#endif
  if(burst<3&&linux_clock_read_exit(firmware_ap.last_reason))return VM_ROUND_CONTINUE;
#ifdef SYLE_RUNTIME_SMP
  /* Let a runnable AP advance past LAPIC EOI and timer rearming in
   * one slot. Yield at PAUSE, preemption, or the host-time/exit budget. */
  if(FW_CPU_COUNT>8&&burst<15&&firmware_ap.last_reason!=40&&firmware_ap.last_reason!=52){
   struct lhc_sample sample;
   if(!ap_reference(&sample)){firmware_ap_failure("burst.clock_sample",true);return VM_ROUND_FAILED;}
   if(sample.tsc-state->slot_start<1500){
    firmware_vm.bsp.firmware_apic.reference=sample.tsc;
    if(!firmware_ap_prepare_entry(&state->vector))return VM_ROUND_FAILED;
    return VM_ROUND_CONTINUE;
   }
  }
#endif
  return VM_ROUND_YIELD;
}
static bool firmware_ap_dispatch_burst(bool collected,unsigned vector){
 struct firmware_ap_continuation state={.collected=collected,.vector=vector};
#ifdef SYLE_RUNTIME_SMP
 state.slot_start=firmware_vm.bsp.firmware_apic.reference;
#endif
 return syle_vm_ctx_repeat(firmware_vm.vm_handle,16,firmware_ap_continue,&state);
}
static bool firmware_ap_sample(void){
 return ft100_sample(&firmware_ap.timer.timer,firmware_vm.bsp.firmware_apic.epoch,firmware_vm.bsp.firmware_apic.reference,0)==FT100_OK;
}
static bool firmware_ap_step(void){
 if(!clock_sync()||!firmware_ap_sample()||!FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page))return false;
#ifdef SYLE_TRACE_L1_LATENCY
 l1_latency_slot(firmware_vm.selected_ap,true,false,firmware_vm.bsp.firmware_apic.reference);
#endif
 bool ok;
#ifdef SYLE_NESTED_VMX
 if(firmware_vm.nested_enabled&&firmware_vm.nested[firmware_vm.selected_ap].entry.suspended){
  firmware_vm.nested_current=&firmware_vm.nested[firmware_vm.selected_ap];
  ok=nested_resume_slice();
  firmware_vm.nested_current=firmware_vm.nested;
 }else
#endif
 {
  unsigned vector=0;
  ok=firmware_ap_prepare_entry(&vector)&&firmware_ap_dispatch_burst(false,vector);
 }
 if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
#ifdef SYLE_TRACE_L1_LATENCY
 if(l1_latency[firmware_vm.selected_ap].active){
  struct lhc_sample sample;
  if(!clock_source.sample(clock_source.ctx,&sample))return false;
  l1_latency_slot(firmware_vm.selected_ap,false,firmware_ap.runnable,sample.tsc);
 }
#endif
 return ok;
}
#if defined(SYLE_HOST_PARALLEL) && !defined(SYLE_RUNTIME_PARALLEL)
static bool firmware_ap_group(fmp_cpu_mask mask,enum lvs_result *bsp_outcome){
 unsigned vectors[FW_CPU_CAPACITY]={0};
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  if(!(mask&(fmp_cpu_bit(id))))continue;
  firmware_vm.selected_ap=id;
  if(!firmware_ap_sample())return firmware_ap_failure("prepare.clock_sample",false);
  if(!FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page))return firmware_ap_failure("prepare.switch_vmcs",false);
  bool ok=firmware_ap_prepare_entry(&vectors[id]);
  if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
  if(!ok)return false;
 }
 fmp_l1_group_run(mask,bsp_outcome);
 /* Commit every entry's interrupt receipt before dispatching exits that
  * can send an IPI or change another vCPU's interrupt state. */
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  if(!(mask&(fmp_cpu_bit(id))))continue;
  firmware_vm.selected_ap=id;
  if(!FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page))return firmware_ap_failure("collect.switch_vmcs",false);
  bool ok=firmware_ap_collect_exit(host_pool.aps[id-1].run,vectors[id]);
  if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
  if(!ok)return false;
 }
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
#endif
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  if(!(mask&(fmp_cpu_bit(id))))continue;
  firmware_vm.selected_ap=id;
  if(!FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page))return firmware_ap_failure("dispatch.switch_vmcs",false);
  bool ok=firmware_ap_dispatch_burst(true,0);
  if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
  if(!ok)return false;
 }
 firmware_vm.selected_ap=1;
 return true;
}
#endif
