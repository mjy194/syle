static bool firmware_apic_mov(const struct fmm_memory *m,const struct fat_exit *e,
                              const uint64_t *g,struct guest_mmio_mov *mov){
 return firmware_device_mov(m,e,g,mov,0xfee00000);
}
static bool linux_imcr_io(uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 uint8_t bytes[15];size_t n=io_instruction_fetch(rip,bytes);
 unsigned port=q>>16;
 if((q&7)||!fpp_encoding(q,len,bytes,n)||(!(q&64)&&(uint16_t)g[3]!=port))return false;
 if(port==0x22&&(q&8))return false;
 if(port==0x23&&firmware_smp.imcr_index!=0x70)return false;
 if(!wr(0x681e,rip+len))return false;
 if(port==0x22)firmware_smp.imcr_index=g[0];
 else if(q&8)g[0]=(g[0]&~UINT64_C(255))|firmware_smp.imcr;
 else firmware_smp.imcr=g[0]&1;
 return true;
}
static struct guest_apic *firmware_lapic(unsigned id){
#ifdef SYLE_M2_WINDOWS
 if(!id&&win_irq_active())return &windows_irq.lapic;
#endif
 return id?&firmware_aps[id-1].apic:&firmware_smp.bsp_linux;
}
static bool linux_lapic_poll(unsigned id,uint64_t *now){
 struct guest_apic *apic=firmware_lapic(id);
 if(active_apic.reference<active_apic.clock.timer.origin)return false;
 uint64_t elapsed=active_apic.reference-active_apic.clock.timer.origin;
 if(elapsed>UINT64_MAX/(10*LAPIC_TIMER_BASE_TICKS))return false;
 *now=elapsed*10*LAPIC_TIMER_BASE_TICKS;
 /* A descheduled vCPU can miss several periodic deadlines, or a new
  * period can expire with its vector already in IRR. Keep the excess in
  * the timer device and offer one edge whenever IRR has room again. */
 uint64_t *backlog=&firmware_smp.timer_backlog[id];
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
  if(!trace->irq_pending)trace->irq_pending=active_apic.reference;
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
#ifdef SYLE_M2_NESTED
static bool nested_l1_irq_poll(uint8_t *vector){
 unsigned id=nested_current-nested_contexts;
 uint64_t now;
 return linux_lapic_poll(id,&now)&&guest_apic_select(firmware_lapic(id),vector);
}
static bool nested_l1_irq_accept(uint8_t vector){
 struct guest_apic *apic=firmware_lapic(nested_current-nested_contexts);
 if(!guest_apic_accept(apic,vector))return false;
#ifdef SYLE_TRACE_L2_CLOCK
 if(vector==0xec)nested_timer_counters[nested_current-nested_contexts].l1_reflect++;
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
#ifdef SYLE_M2_WINDOWS
 win_pmu_interrupt(id?&firmware_aps[id-1].native:&native,apic);
 if(apic->nmi_pending){
  if(!win_nmi_before(apic,injected))return false;
  if(*injected)return true;
 }
#endif
 bool selected=guest_apic_select(apic,&vector);
 if(selected&&(!rd(0x6820,&flags)||!rd(0x4824,&block)||!rd(0x4016,&event)))return false;
 if(!selected||!(flags&512)||(block&3)||event){
#ifdef SYLE_TRACE_L1_LATENCY
  struct l1_latency *t=&l1_latency[id];
  if(id&&t->active&&t->irq_pending){
   uint64_t age=active_apic.reference-t->irq_pending;
   if(age>t->blocked_age){
    const struct firmware_ap_cpu *ap=&firmware_aps[id-1];
    t->blocked_age=age;t->blocked_rip=ap->last_rip;t->blocked_exit=ap->last_reason;
    t->blocked_operand=ap->last_reason==48?ap->last_operand:0;
    t->blocked_gate=!selected?1:!(flags&512)?2:(block&3)?3:4;
   }
  }
#endif
  return true;
 }
 if(!wr(0x4016,0x80000000u|vector))return false;
 *injected=vector;return true;
}
static bool linux_lapic_after(unsigned id,unsigned vector,uint64_t reason,uint64_t vectoring){
 struct guest_apic *apic=firmware_lapic(id);
 if((reason>>16)||(vectoring&0x80000000)||(vector!=2&&!guest_apic_accept(apic,vector))||!wr(0x4016,0))return false;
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
  uint64_t delay=active_apic.reference-trace->irq_pending;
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
 if(!firmware_lapic_register(apic,off,write,value,now,&effect))return false;
#ifdef SYLE_M2_WINDOWS
 if(id&&write&&off==0x80&&firmware_aps[id-1].tpr_shadow)
  *firmware_aps[id-1].tpr_shadow=apic->irq.tpr;
 if(effect.level&&!ioapic_eoi(&windows_irq.io,effect.vector))return false;
#endif
 if(write&&off==0xf0&&apic==&firmware_smp.bsp_linux)firmware_smp.svr_changes++;
 if(write&&(off==0x380||apic->timer.lvt!=old_lvt))
  firmware_smp.timer_backlog[id]=0;
 return true;
}
static bool linux_bsp_mmio(const struct fmm_memory *m,const struct fat_exit *e){
 struct guest_mmio_mov mov;
 if(!firmware_apic_mov(m,e,native.gpr,&mov))return false;
 uint32_t off=e->physical-0xfee00000,value=mov.store_value;
 if(!firmware_smp.handoff){
  if(!mov.write)return fiap_mmio(&active_apic.device,&irq_session,native.gpr,m,e,0,pic_write)==FAT_COMMITTED;
  if(off!=0xf0||(value&0x100)||!irq_session.ready||!irq_session.owner.masked||
     irq_session.owner.pending||irq_session.owner.in_service||irq_session.owner.reserved||
     irq_session.active_attempt||disk_pic_run.inflight||disk_pic_window||irq_window.armed)return false;
  /* The legacy source retains the firmware countdown separately from
   * the MMIO register bank. Carry its masked periodic phase into Linux. */
  const struct fti_owner *owner=&irq_session.owner;
  if(owner->origin!=active_apic.clock.timer.origin||owner->deadline_bus>UINT64_MAX/LAPIC_TIMER_BASE_TICKS)return false;
  firmware_smp.bsp_linux=active_apic.device.apic;
  struct lapic_timer *timer=&firmware_smp.bsp_linux.timer;
  timer->lvt=(3u<<16)|FTI_VECTOR;
  timer->divide=0xb;
  timer->initial=FTI_PERIOD_BUS;
  timer->period=FTI_PERIOD_BUS*LAPIC_TIMER_BASE_TICKS;
  timer->deadline=owner->deadline_bus*LAPIC_TIMER_BASE_TICKS;
  timer->armed=true;
  firmware_smp.handoff=true;
 }
 if(!linux_lapic_register(0,off,mov.write,&value))return false;
 if(!mov.write&&!reg_write(mov.reg,value))return false;
 return (!(e->rflags&0x10000)||wr(0x6820,e->rflags&~UINT64_C(0x10000)))&&wr(0x681e,mov.next_rip);
}
static bool firmware_ap_init(void){
 if(!FW_SWITCH(host.vmcs_page,firmware_ap.page))return false;
 /* INIT preserves the FP image, MSR bank, cache control bits and PAT. */
 uint64_t cache_bits=firmware_ap.mode.cr0&UINT64_C(0x60000000),pat;
 struct fcm_state reset={.cr0=cache_bits|16};
 bool ok=rd(0x2804,&pat)&&
#ifdef SYLE_M2_HOST_PARALLEL
         fmp_reset_vcpu(firmware_ap_id)&&
#else
         fwh_program_reset(&host,(uintptr_t)(fallback_stack+sizeof fallback_stack),(uintptr_t)fallback)&&
#endif
         wr(0x2804,pat)&&
         commit_vcpu_mode(&firmware_ap.mode,&reset)&&(!firmware_smp.handoff||wr(0x4004,
#ifdef SYLE_M2_WINDOWS
    win_irq_active()?0x40:
#endif
    0x42));
#ifdef SYLE_M2_WINDOWS
 if(ok&&win_irq_active()){
  ok=win_tpr_bind(&firmware_ap.tpr_page,&firmware_ap.tpr_shadow,0);
#ifdef SYLE_M2_HOST_PARALLEL
  if(ok)ok=win_bind_lists(firmware_ap_id)&&win_enable_msr_bitmap();
  if(ok&&windows_irq.native_pause)ok=win_allow_native_pause();
#endif
 }
#endif
 if(!FW_SWITCH(firmware_ap.page,host.vmcs_page))fatal();
 if(!ok)return false;
 for(unsigned i=0;i<15;i++)firmware_ap.native.gpr[i]=host.plan.gpr[i];
 firmware_ap.native.cr2=0;
#ifdef SYLE_DEBUG_L1_PF
 debug_pf[firmware_ap_id]=(struct debug_pf_cpu){0};
#endif
#ifdef SYLE_M2_WINDOWS
 firmware_ap.win_tsc=(struct win_tsc_binding){0};
 firmware_ap.native_paging=false;
 firmware_ap.spin_rip=firmware_ap.spin_retry=0;
#endif
 firmware_ap.debug=(struct fbd_bank){0};
 firmware_smp.timer_backlog[firmware_ap_id]=0;
#ifdef SYLE_TRACE_WINDOWS_IPI
 for(unsigned v=0;v<256;v++)win_pending_ipi[firmware_ap_id][v]=0;
#endif
 guest_apic_init_mode(&firmware_ap.apic,0,false);
 firmware_ap.timer=(struct ft100_mmio){0};
 if(!ft100_mmio_init(&firmware_ap.timer,active_apic.epoch,active_apic.reference,clock_source.max_gap))return false;
 firmware_ap.gp_pending=false;
 firmware_ap.initialized=true;
 firmware_ap.runnable=false;
 firmware_ap.halt_if=false;
#ifdef SYLE_M2_RUNTIME_SMP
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
#ifdef SYLE_M2_WINDOWS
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
#ifdef SYLE_M2_HOST_PARALLEL
#ifdef SYLE_M2_RUNTIME_PARALLEL
  if(fmp_owner(id)!=fmp_owner(sender))fmp_cross_ipis++;
#else
  if(id!=sender)fmp_cross_ipis++;
#endif
#endif
 }
 return true;
}
#if defined(SYLE_M2_WINDOWS) && defined(SYLE_M2_NESTED)
static bool nested_lapic_register(unsigned id,unsigned off,bool write,uint32_t *value){
 if(!firmware_smp.handoff||id>=FW_CPU_COUNT)return false;
 if(off==0x20&&!write){*value=id<<24;return true;}
 if(off!=0x300&&off!=0x310){
  if(!id)return win_bsp_lapic_register(off,write,value);
  return linux_lapic_register(id,off,write,value);
 }
 struct guest_apic *apic=firmware_lapic(id);
 uint32_t high=id?(uint32_t)(apic->icr>>32):firmware_smp.icr_high;
 uint32_t low=id?(uint32_t)apic->icr:firmware_smp.icr_low;
 if(!write){*value=off==0x310?high:low;return true;}
 if(off==0x310)high=*value&0xff000000;
 else{
  if(!firmware_lapic_ipi(id,high,*value))return false;
  low=*value;
 }
 if(id)apic->icr=((uint64_t)high<<32)|low;
 else{firmware_smp.icr_low=low;firmware_smp.icr_high=high;}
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
  active_apic.device.apic.irq.tpr=tpr;
  if(windows_irq.shadow)*windows_irq.shadow=tpr;
 }else if(firmware_aps[id-1].tpr_shadow){
  *firmware_aps[id-1].tpr_shadow=tpr;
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
 win_pmu_interrupt(id?&firmware_aps[id-1].native:&native,apic);
 uint64_t now;
 if(!linux_lapic_poll(id,&now))return -1;
 if(apic->nmi_pending&&!(pin&8)){
  if(guest_apic_nmi_ready(block,*entry_event)){
   apic->nmi_pending=false;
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
  if(!guest_apic_accept(apic,vector))return -1;
  if(!id){windows_irq.staged++;windows_irq.accepted++;}
  *entry_event=0x80000000u|vector;
  return 1;
 }
 if(!(rflags&0x200)||(block&3))*want_window=true;
 return 0;
}
#endif
static bool firmware_icr(const struct fmm_memory *m,const struct fat_exit *e){
 static const unsigned indices[]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 struct guest_mmio_mov mov;
 if(!firmware_apic_mov(m,e,native.gpr,&mov))return false;
 bool high=e->physical==0xfee00310;
 uint32_t value=mov.store_value;
 if(mov.write&&!high){
  unsigned shorthand=(value>>18)&3,delivery=(value>>8)&7;
  if((!delivery||delivery==4)&&firmware_smp.handoff){
   if(!firmware_lapic_ipi(0,firmware_smp.icr_high,value))return false;
  }else{
   unsigned dest=firmware_smp.icr_high>>24;
   if((value&~UINT32_C(0xcc7ff))||(delivery!=5&&delivery!=6)||
      (delivery==5&&(value&255))||
      (shorthand!=3&&(shorthand||!dest||dest>=FW_CPU_COUNT)))return false;
   for(unsigned id=1;id<FW_CPU_COUNT;id++){
    if(shorthand!=3&&id!=dest)continue;
    firmware_ap_id=id;
    bool ok=true;
    if(delivery==5){
     if(!(value&0x8000)||(value&0x4000))ok=firmware_ap_init();
    }else if(firmware_ap.initialized){
     uint32_t vector=value&255;
     ok=FW_SWITCH(host.vmcs_page,firmware_ap.page);
     if(ok){
      ok=wr(0x0802,vector<<8)&&wr(0x6808,vector<<12)&&wr(0x681e,0);
      if(!FW_SWITCH(firmware_ap.page,host.vmcs_page))fatal();
      if(ok){firmware_ap.initialized=false;firmware_ap.runnable=true;}
     }
    }
    firmware_ap_id=1;
    if(!ok)return false;
   }
  }
 }
 if((e->rflags&0x10000)&&!wr(0x6820,e->rflags&~UINT64_C(0x10000)))return false;
 if(!mov.write){
  uint32_t loaded=high?firmware_smp.icr_high:firmware_smp.icr_low;
  if(mov.reg==4){if(!wr(0x681c,loaded))return false;}
  else native.gpr[indices[mov.reg]]=loaded;
 }else if(high)firmware_smp.icr_high=value&0xff000000;
 else firmware_smp.icr_low=value;
 return wr(0x681e,mov.next_rip);
}

static void firmware_cpu_identity(uint32_t leaf,uint32_t sub,unsigned id,struct fcp_result *r){
#if defined(SYLE_M2_RUNTIME_SMP) || defined(SYLE_M2_WINDOWS)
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
 struct fmm_memory m={.memory=&mem,.ap_startup_cache_state=true,.advanced_ept_info=!!(host.caps.ept&(UINT64_C(1)<<22))};
 uint64_t ar,cs,vector,event;
 if(!rd(0x2400,&e.physical)||!rd(0x640a,&e.linear)||!rd(0x681c,&e.rsp)||
    !rd(0x6820,&e.rflags)||!rd(0x4824,&e.blocking)||!rd(0x6822,&e.pending_debug)||
    !rd(0x681a,&e.dr7)||!rd(0x4016,&event)||!rd(0x4408,&vector)||
    !rd(0x680c,&e.ds_base)||!rd(0x6806,&e.es_base)||!rd(0x680a,&e.ss_base)||
    !rd(0x6800,&m.cr0)||!rd(0x6802,&m.cr3)||!rd(0x6804,&m.cr4)||!rd(0x2806,&m.efer)||
    !rd(0x6808,&m.cs_base)||!rd(0x4816,&ar)||!rd(0x0802,&cs))return false;
 m.cs_ar=ar;m.cs_selector=cs;e.vectoring=vector&0x80000000;e.entry_event=event;
 firmware_ap.last_operand=e.physical;
#ifdef SYLE_M2_WINDOWS
 if((e.physical&~UINT64_C(4095))==0xfec00000&&win_irq_active())
  return win_irq_mmio(&m,&e,0xfec00000,firmware_ap.native.gpr);
#endif
 if((e.physical&~UINT64_C(4095))==0xfed00000)return firmware_hpet_mmio(&m,&e,firmware_ap.native.gpr);
 struct guest_mmio_mov mov;
 if(!firmware_apic_mov(&m,&e,firmware_ap.native.gpr,&mov))return false;
 uint32_t offset=e.physical-0xfee00000,value=mov.store_value;
 firmware_ap.mmio_value=value;
 struct guest_apic_effect effect={0};
 if(!mov.write&&offset==0x20)value=firmware_ap_id<<24;
 /* The AP has no wired LINT pins in this topology. The legacy PIC is
  * connected exclusively to BSP LINT0. Preserve the programmed LVTs. */
 else if(firmware_smp.handoff){
  if(offset==0x310){
   if(mov.write)firmware_ap.apic.icr=((uint64_t)(value&0xff000000)<<32)|(uint32_t)firmware_ap.apic.icr;
   else value=firmware_ap.apic.icr>>32;
  }else if(offset==0x300){
   if(mov.write){
    if(!firmware_lapic_ipi(firmware_ap_id,firmware_ap.apic.icr>>32,value))return false;
    firmware_ap.apic.icr=(firmware_ap.apic.icr&~UINT64_C(0xffffffff))|value;
   }else value=(uint32_t)firmware_ap.apic.icr;
  }else if(!linux_lapic_register(firmware_ap_id,offset,mov.write,&value))return false;
 }
 else if(mov.write&&offset==0x350&&value==0x700)firmware_ap.apic.lvt[3]=value;
 else if(mov.write&&offset==0x360&&value==0x400)firmware_ap.apic.lvt[4]=value;
 else if(mov.write&&offset==0xf0&&!(value&~0x1ffu))firmware_ap.apic.irq.svr=value|15;
 else if(offset==0x320||offset==0x380||offset==0x390||offset==0x3e0){
  if(ft100_mmio_access(&firmware_ap.timer,active_apic.epoch,active_apic.reference,
                       !!(firmware_ap.apic.irq.svr&0x100),offset,4,mov.write,&value)!=FT100_OK)return false;
 }else if((mov.write&&offset==0x300)||
         !guest_apic_mmio(&firmware_ap.apic,offset,4,mov.write,&value,0,&effect))return false;
 if((e.rflags&0x10000)&&!wr(0x6820,e.rflags&~UINT64_C(0x10000)))return false;
 if(!mov.write){
  if(mov.reg==4){if(!wr(0x681c,value))return false;}
  else firmware_ap.native.gpr[indices[mov.reg]]=value;
 }
 return wr(0x681e,mov.next_rip);
}
static bool ap_reference(struct lhc_sample *s){
 return safe()&&clock_source.sample(clock_source.ctx,s)&&s->cpu==clock_source.properties.cpu&&
        s->epoch==active_apic.epoch&&s->tsc>=active_apic.reference&&
        s->tsc-active_apic.reference<=clock_source.max_gap;
}
static bool ap_cache_sample(void *unused){
 (void)unused;struct lhc_sample sample;return ap_reference(&sample);
}
/* Parallel SIPIs can reach the shared Linux trampoline together. Retire
 * its PAUSE in real mode so the next slot can run the lock holder. */
static bool firmware_ap_real_pause(uint64_t rip,unsigned len){
 uint64_t cs,base,flags,blocking,pending,event,vector;
 uint8_t bytes[2];
 if(len!=2||rip>UINT16_MAX-2||
    !rd(0x0802,&cs)||cs>UINT16_MAX||!rd(0x6808,&base)||base!=cs*16||
    !rd(0x6820,&flags)||!(flags&2)||(flags&~UINT64_C(0x250ed7))||
    !rd(0x4824,&blocking)||blocking>2||(blocking==1&&!(flags&0x200))||
    !rd(0x6822,&pending)||pending||!rd(0x4016,&event)||event||
    !rd(0x4408,&vector)||(vector&0x80000000)||
    !fwm_read_ram(&mem,base+rip,bytes,sizeof bytes)||bytes[0]!=0xf3||bytes[1]!=0x90)return false;
 return (!(flags&0x10000)||wr(0x6820,flags&~UINT64_C(0x10000)))&&
        (!blocking||wr(0x4824,0))&&wr(0x681e,rip+len);
}
/* Faulting MSR instructions resume at their original RIP. */
static bool firmware_ap_msr_gp(void){
 uint64_t event,flags;
 if(!firmware_smp.handoff||!firmware_ap.mode.ia32e||firmware_ap.gp_pending||
    !rd(0x4016,&event)||event||!rd(0x6820,&flags)||
    !wr(0x4018,0)||!wr(0x401a,0)||!wr(0x6820,flags|0x10000)||
    !wr(0x4016,0x80000b0d))return false;
 firmware_ap.gp_pending=true;
 return true;
}
/* Read exit-only fields while the failed AP VMCS is still selected.
 * Preparation and switch failures have no current exit to diagnose. */
static bool firmware_ap_failure(const char *step,bool current_exit){
 log_text("FMG.AP_FAILURE step=");log_text(step);log_text(" cpu=");log_hex(firmware_ap_id);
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
static bool firmware_ap_exit(const char **step){
 static const unsigned indices[]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 uint64_t *g=firmware_ap.native.gpr;
 uint64_t q=firmware_ap.last_qual,reason=firmware_ap.last_reason,len;
 #ifdef SYLE_DEBUG_L1_PF
 if(reason==0 && debug_pf[firmware_ap_id].armed)
  return debug_pf_exit(firmware_ap_id,&firmware_ap.native,q);
#endif
 if(reason==48)return firmware_ap_mmio();
 if(reason==52)return wr(0x482e,UINT64_C(1)<<(28-host.caps.timer_shift));
 if(!rd(0x440c,&len)){*step="dispatch.read_length";return false;}
 if(!len||len>15){*step="dispatch.invalid_length";return false;}
 struct fcm_state *current=&firmware_ap.mode,next;
#ifdef SYLE_M2_WINDOWS
 if(reason==55){
  uint64_t flags;
  if(len!=3||!(current->cr4&FCM_OSXSAVE)||!rd(0x6820,&flags))return false;
  uint64_t value=((uint64_t)(uint32_t)g[3]<<32)|(uint32_t)g[0];
  if(!fcm_xcr0_write(&firmware_ap.native.guest_xcr0,g[2],value))return firmware_ap_msr_gp();
  return (!(flags&0x10000)||wr(0x6820,flags&~UINT64_C(0x10000)))&&wr(0x681e,firmware_ap.last_rip+len);
 }
 if(reason==15){
  uint64_t cs,flags;
  if(len!=2||!rd(0x0802,&cs)||!rd(0x6820,&flags))return false;
  uint64_t count;
  if(!gpm_rdpmc(&firmware_ap.native.pmu,firmware_ap.native.pmu_available,g[2],cs&3,current->cr4,&count))return firmware_ap_msr_gp();
  g[0]=(uint32_t)count;g[3]=count>>32;
  return (!(flags&0x10000)||wr(0x6820,flags&~UINT64_C(0x10000)))&&wr(0x681e,firmware_ap.last_rip+len);
 }
#endif
 if(reason==14&&firmware_smp.handoff&&current->ia32e){
  bool scaled_tsc=false;
#ifdef SYLE_M2_WINDOWS
  scaled_tsc=firmware_ap.win_tsc.sequence!=0;
#elif defined(SYLE_M2_RUNTIME_SMP)
  scaled_tsc=firmware_ap.tsc_sequence!=0;
#endif
  return disk_cpu_invlpg(g,firmware_ap.last_rip,q,len,scaled_tsc);
 }
#ifdef SYLE_M2_NESTED
 if(nested_enabled&&((reason>=19&&reason<=27)||reason==53||reason==50||(reason==31&&nested_msr_supported(g[2])))){
  uint64_t flags,cs,block,vector;
  if(!rd(0x0802,&cs)||(cs&3)||!rd(0x6820,&flags)||!rd(0x4824,&block)||block||
     !rd(0x4408,&vector)||(vector&0x80000000))return false;
  if(reason==31)return nested_read_msr(g,firmware_ap.last_rip,len);
  return nested_root_instruction(reason,firmware_ap.last_rip,len,q,flags);
 }
#endif
 if(reason==28){
  unsigned cr=q&15,access=(q>>4)&3,index=(q>>8)&15;
#ifdef SYLE_M2_WINDOWS
  if(cr==8&&current->ia32e&&firmware_smp.handoff){
   uint64_t value,cs,flags;
   if((q&~UINT64_C(0xf3f))||access>1||!rd(0x0802,&cs)||(cs&3)||!rd(0x6820,&flags))return false;
   if(!access){
    if(!vcpu_reg_read(g,index,&value)||value>15)return false;
    firmware_ap.apic.irq.tpr=value<<4;
   }else if(!vcpu_reg_write(g,index,firmware_ap.apic.irq.tpr>>4))return false;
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
#ifdef SYLE_M2_WINDOWS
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
 }else if(reason==54){
  uint64_t cs,secondary;
  uint8_t bytes[15];
  size_t available=io_instruction_fetch(firmware_ap.last_rip,bytes);
  if(!(current->cr0&1)){
   uint64_t base,limit;
   if(!rd(0x6808,&base)||!rd(0x4802,&limit)||firmware_ap.last_rip>=limit||
      base>FWM_RAM_SIZE-2||firmware_ap.last_rip>FWM_RAM_SIZE-base-2||
      !fwm_read_ram(&mem,base+firmware_ap.last_rip,bytes,2))return false;
   available=2;
  }
  bool attempted=false;
  if(!rd(0x0802,&cs)||!rd(0x401e,&secondary)||!(secondary&64)||!fwb_cache_allowed())return false;
  return fwb_apply(&firmware_ap.cache,reason,q,firmware_ap.last_rip,len,cs&3,
                   bytes,available,true,true,&attempted,ap_cache_sample,cache_maintain,pic_write);
 }else if(reason==29){
  struct fcmd_gate gate;
  uint64_t flags,cs,event,vector,blocking,regs[16];
  uint8_t bytes[15];
  size_t count=io_instruction_fetch(firmware_ap.last_rip,bytes);
  if(!de_gate(&gate)||!rd(0x0802,&cs)||(cs&3)||!current->ia32e||
     !rd(0x4016,&event)||event||!rd(0x4408,&vector)||(vector&0x80000000)||
     !rd(0x4824,&blocking)||(blocking&~UINT64_C(8))||!rd(0x6820,&flags)||!rd(0x681c,&regs[4]))return false;
  for(unsigned i=0;i<16;i++)if(i!=4)regs[i]=g[indices[i]];
  if(!fbd_apply(&firmware_ap.debug,regs,firmware_ap.last_rip,flags,q,len,bytes,count,0,irq_write))return false;
  for(unsigned i=0;i<16;i++)if(i!=4)g[indices[i]]=regs[i];
  return true;
 }else if(reason==12){
  uint64_t flags,block;
  if(len!=1||!rd(0x6820,&flags)||!rd(0x4824,&block)||(block&~UINT64_C(0xb))||(block&3)==3||
     ((block&3)&&!wr(0x4824,block&~UINT64_C(3))))return false;
  firmware_ap.halt_if=(flags&512)!=0;
  firmware_ap.runnable=false;
 }else if(reason==40){
#ifdef SYLE_TRACE_L1_LATENCY
  if(l1_latency[firmware_ap_id].active)l1_latency[firmware_ap_id].pauses++;
#endif
  struct fpa_trace trace={0};
  bool real=!(current->cr0&1);
  bool ok=real?firmware_ap_real_pause(firmware_ap.last_rip,(unsigned)len):
   fpa_handle(&firmware_ap.pause,&mem,true,0,pause_read,pic_write,&trace)==FAT_COMMITTED;
#ifdef SYLE_M2_WINDOWS
  /* Give the lock owner a bounded head start on repeated PAUSE at one RIP.
   * Interrupt and device state remain pending for the next slot. */
  if(ok&&firmware_smp.handoff){
   if(firmware_ap.spin_rip==firmware_ap.last_rip)
    firmware_ap.spin_retry=active_apic.reference+500; /* 50 us at 10 MHz */
   firmware_ap.spin_rip=firmware_ap.last_rip;
  }
#endif
#ifdef SYLE_M2_RUNTIME_SMP
  /* A startup lock or CPU-online barrier needs a different vCPU to run. */
  if(ok&&firmware_smp.handoff&&FW_CPU_COUNT>8&&(real||!(trace.flags&0x200)))
   firmware_ap.pause_until=active_apic.reference+(real?3000u:1000u);
#endif
  return ok;
 }else if(reason==30&&firmware_smp.handoff){
  unsigned port=q>>16;
#ifdef SYLE_M2_WINDOWS
  if(port==0xcf9||(port==0x64&&!(q&8)&&(uint8_t)g[0]==0xfe))
   return persistent_cpu_reset(g,firmware_ap.last_rip,q,len);
  if(port==0x60||port==0x64){
   uint64_t selector;
   return rd(0x0802,&selector)&&!(selector&3)&&win_ps2_io(g,firmware_ap.last_rip,q,len);
  }
#endif
  uint8_t bytes[15];size_t n=io_instruction_fetch(firmware_ap.last_rip,bytes);
  uint64_t ip=firmware_ap.last_rip,cs;
#ifdef SYLE_M2_WINDOWS
  if(port==0x3f8&&(q&16))return rd(0x0802,&cs)&&!(cs&3)&&disk_tick()&&disk_uart_outs(g,ip,q,len);
#endif
  if(!rd(0x0802,&cs)||(cs&3)||!fpp_encoding(q,len,bytes,n)||!disk_tick())return false;
  if(port>=0x3f8&&port<=0x3ff)return disk_uart_io(g,ip,q,len);
#ifdef SYLE_M2_WINDOWS
  if(port==0x61||port==0x42||(port==0x43&&((uint8_t)g[0]>>6)==2)){
   bool ok=disk_cpu_pit2_io(g,ip,q,len);
   return ok;
  }
  if(port==0x70||port==0x71){
   uint64_t flags,blocking,pending,vector;
   if(!rd(0x6820,&flags)||!rd(0x4824,&blocking)||!rd(0x6822,&pending)||
      !rd(0x4408,&vector)||(vector&(1u<<31)))return false;
   return firmware_cmos_port(g,port,ip,q,len,cs,flags,blocking,pending,0,false);
  }
#endif
  if(port==0x22||port==0x23)return linux_imcr_io(g,ip,q,len);
  if(port==0x80)return lp80_io(&disk_post,g,ip,0,30,q,len,0,irq_write);
  if(port==0x20||port==0x21||port==0xa0||port==0xa1){
   uint64_t flags;
   return disk_pic_active&&rd(0x6820,&flags)&&lpd_ports(&disk_legacy,g,ip,q,len,flags,0,irq_write);
  }
  if(port==0xcfb)return persistent_cpu_config_probe(g,ip,q,len);
  if(disk_port(port))return disk_cpu_io(g,ip,q,len,false);
  if(port>=0xcfc&&port<=0xcff){
   uint32_t device=pci.pci.address&0x80ffff00;
   if(device==0x80001800)return disk_cpu_io(g,ip,q,len,true);
   if(device==0x80003800)return console_cpu_config(g,ip,q,len);
#ifdef SYLE_FIRMWARE_PERSISTENT
   if(device==0x80001000u||device==0x80002000u||device==0x80002800u||device==0x80003000u||device==0x8000f800u)
    return pci_pt_cpu_config((pci.pci.address>>11)&31u,g,ip,q,len);
#endif
  }
  /* PCI and ACPI PM ports use the same device and decoder on every CPU. */
  bool ok=fpp_io(&pci,g,ip,0,q,len,active_apic.epoch,active_apic.reference,bytes,n,true,0,pic_write);
#ifdef SYLE_M2_WINDOWS
  if(ok&&q==0xb0040009)win_first_exit(&firmware_ap.pm1_read_seen,"WIN.AP_PM1_READ cpu=",firmware_ap_id);
#endif
  return ok;
 }else if(ftsc_handles(&virtual_tsc,reason,(uint32_t)g[2])){
  uint64_t cs,flags;
  if(len!=2||!rd(0x0802,&cs)||((cs&3)&&(reason!=16||(current->cr4&4)))||!rd(0x6820,&flags))return false;
  struct lhc_sample sample;
  if(!ap_reference(&sample))return false;
  uint64_t value=sample.tsc-virtual_tsc.origin;
#ifdef SYLE_M2_WINDOWS
  bool adjust=reason!=16&&(uint32_t)g[2]==0x3b;
  if(reason==32){
   uint64_t operand=((uint64_t)(uint32_t)g[3]<<32)|(uint32_t)g[0];
   firmware_ap.tsc_adjustment=adjust?operand:operand-value;
  }else{
   value=(adjust?0:value)+firmware_ap.tsc_adjustment;
   g[0]=(uint32_t)value;g[3]=value>>32;
  }
#else
  g[0]=(uint32_t)value;g[3]=value>>32;
#endif
  if((flags&0x10000)&&!wr(0x6820,flags&~UINT64_C(0x10000)))return false;
 }else if(reason==10){
  struct fcp_result r;
  if(!fcats_query(&cpu,tsc_source_ready(),(uint32_t)g[0],(uint32_t)g[2],&r))return false;
#ifdef SYLE_TRACE_L1_LATENCY
  if(!l1_latency_cpuid(firmware_ap_id,(uint32_t)g[0],(uint32_t)g[2],&r))
#endif
  firmware_cpu_identity((uint32_t)g[0],(uint32_t)g[2],firmware_ap_id,&r);
#ifdef SYLE_M2_NESTED
  if(nested_enabled&&(uint32_t)g[0]==1)r.c|=1u<<5;
#endif
#ifdef SYLE_M2_WINDOWS
  win_report_cpu_identity(&win_identity,(uint32_t)g[0],&r);
  win_xstate_cpuid((uint32_t)g[0],(uint32_t)g[2],firmware_ap.native.extra_cr4,current->cr4,&r);
  if((uint32_t)g[0]==10&&firmware_ap.native.pmu_available)
   r=(struct fcp_result){GPM_CPUID_EAX,GPM_CPUID_EBX,0,0};
#endif
  g[0]=r.a;g[1]=r.b;g[2]=r.c;g[3]=r.d;
 }else if(reason==31||reason==32){
  uint32_t msr=g[2];
  firmware_ap.last_operand=msr;
#ifdef SYLE_M2_WINDOWS
  uint64_t operand=((uint64_t)(uint32_t)g[3]<<32)|(uint32_t)g[0];
  bool write=reason==32;
  enum gpm_result pmu=gpm_guest_msr(&firmware_ap.native.pmu,firmware_ap.native.pmu_available,msr,write,&operand);
  enum win_msr_result modeled=pmu==GPM_UNKNOWN?win_model_msr(&firmware_ap.win_msrs,msr,write,&operand):
   pmu==GPM_OK?WIN_MSR_VALID:WIN_MSR_INVALID;
  if(msr==0x277){
   if(write&&!win_types(operand,true))return firmware_ap_msr_gp();
   if(write?!wr(0x2804,operand):!rd(0x2804,&operand))return false;
   modeled=WIN_MSR_VALID;
  }
  if(modeled==WIN_MSR_INVALID)return firmware_ap_msr_gp();
  if(modeled==WIN_MSR_VALID){
   if(!write){g[0]=(uint32_t)operand;g[3]=operand>>32;}
   return wr(0x681e,firmware_ap.last_rip+len);
  }
#endif
  if(current->ia32e&&firmware_smp.handoff&&disk_linux_msr_supported(msr))return disk_cpu_msr(g,&firmware_ap.state,&firmware_ap.microcode,firmware_ap.last_rip,reason,len);
  if(msr==0x8b)return lmc_msr(&firmware_ap.microcode,g,firmware_ap.last_rip,0,reason,len,0,pic_write);
  if(msr==0x17&&reason==31){
   struct fcp_result signature;
   uint64_t value;
   if(!fcats_query(&cpu,tsc_source_ready(),1,0,&signature)||!fpid_read(signature.a,msr,&value))return false;
   g[0]=(uint32_t)value;g[3]=value>>32;
  }else if(msr==0xc0000080&&reason==32){
   uint64_t value=((uint64_t)(uint32_t)g[3]<<32)|(uint32_t)g[0];
   if(!de_mode_write(current,FCM_EFER,value,&next)||!commit_vcpu_mode(current,&next))return false;
  }else if(msr==0x1b){
   /* APs expose an enabled xAPIC with the BSP bit clear. Windows can
    * restore that value without changing the virtual controller. */
   const uint64_t base=UINT64_C(0xfee00800);
   if(reason==31){g[0]=(uint32_t)base;g[3]=0;}
   else if((((uint64_t)(uint32_t)g[3]<<32)|(uint32_t)g[0])!=base)return firmware_ap_msr_gp();
  }else if(reason==31&&msr==0xc0000080){
   uint64_t value=current->efer;
   g[0]=(uint32_t)value;g[3]=value>>32;
  }else return firmware_ap_msr_gp();
 }else {*step="dispatch.unhandled_exit";return false;}
 return wr(0x681e,firmware_ap.last_rip+len);
}

static bool linux_clock_read_exit(uint64_t reason){
 uint64_t flags,gpa,q;
 return rd(0x6820,&flags)&&!(flags&0x200)&&
        (reason==16||(reason==48&&rd(0x2400,&gpa)&&gpa==0xfed000f0&&
                      rd(0x6400,&q)&&(q&7)==1));
}
#ifdef SYLE_M2_NESTED
static bool linux_nested_register_exit(uint64_t reason){
 uint64_t info,flags;
 return (reason==23||reason==25)&&rd(0x440e,&info)&&(info&(1u<<10))&&
        rd(0x6820,&flags)&&!(flags&0x200);
}
#endif
/* Keep the advertised 10 MHz clock, using VMX scaling only while the
 * conversion from the outer hypervisor's reference page is valid. */
#ifdef SYLE_M2_RUNTIME_SMP
static bool firmware_ap_tsc_update(void){
 const uint32_t offset_bit=1u<<3,exit_bit=1u<<12,scale_bit=1u<<25;
 uint32_t seq=0;
#ifdef SYLE_M2_RUNTIME_PARALLEL
 const unsigned owner=fmp_owner(firmware_ap_id);
 if(!owner||fmp_aps[owner-1].tsc_uncertainty<=16384)
#endif
 if(firmware_smp.handoff&&firmware_ap.mode.ia32e&&FW_CPU_COUNT>8&&
    !(host.caps.primary&exit_bit)&&(host.caps.primary&((uint64_t)offset_bit<<32))&&
    (host.caps.secondary&((uint64_t)scale_bit<<32))&&m2_hv_ref.vmx_multiplier&&
    m2_hv_ref_sequence_valid(m2_hv_ref.verified_sequence))
  seq=m2_hv_ref.verified_sequence;
 if(seq==firmware_ap.tsc_sequence)return true;
 uint64_t primary,secondary;
 if(!rd(0x4002,&primary)||!rd(0x401e,&secondary))return false;
#ifdef SYLE_M2_RUNTIME_PARALLEL
 /* Ordinary EPT guest, VPID disabled. Guest INVLPG may execute locally
  * when the VMX controls allow it. EPT mutations keep their shootdowns. */
 if(FW_CPU_COUNT>32&&!(host.caps.primary&(1u<<9)))primary&=~(UINT64_C(1)<<9);
#endif
 if(seq){
  if(!wr(0x2032,m2_hv_ref.vmx_multiplier)||!wr(0x2010,m2_hv_ref.vmx_offset-virtual_tsc.origin)||
     !wr(0x4002,(primary&~exit_bit)|offset_bit)||!wr(0x401e,secondary|scale_bit))return false;
 }else if(!wr(0x4002,(primary&~offset_bit)|exit_bit)||!wr(0x401e,secondary&~scale_bit))return false;
 firmware_ap.tsc_sequence=seq;
 return true;
}
#endif
static bool firmware_ap_prepare_entry(unsigned *vector){
 #ifdef SYLE_DEBUG_L1_PF
 if(!debug_pf_control(firmware_ap_id))return firmware_ap_failure("prepare.debug_pf",false);
 if(!debug_pf[firmware_ap_id].pending)
#endif
 if(firmware_smp.handoff&&!linux_lapic_before(firmware_ap_id,vector))return firmware_ap_failure("prepare.lapic_before",false);
 unsigned shift=20;
#ifdef SYLE_M2_WINDOWS
 bool eligible=firmware_ap.mode.ia32e;
 if(eligible&&win_irq_active()&&!win_enable_paging(&firmware_ap.native_paging))return firmware_ap_failure("prepare.enable_paging",false);
#ifdef SYLE_M2_HOST_PARALLEL
 unsigned owner=fmp_owner(firmware_ap_id);
 eligible=eligible&&(!owner||fmp_aps[owner-1].tsc_uncertainty<=16384);
#endif
 if(!win_tsc_update(&firmware_ap.win_tsc,firmware_ap.tsc_adjustment,eligible))return firmware_ap_failure("prepare.update_tsc",false);
 if(windows_irq.native_pause)shift=17;
#endif
#ifdef SYLE_M2_RUNTIME_SMP
 if(FW_CPU_COUNT>8)shift=17;
#endif
 uint64_t ticks=(UINT64_C(1)<<shift)>>host.caps.timer_shift;
 return !firmware_smp.handoff||wr(0x482e,ticks?ticks:1)||firmware_ap_failure("prepare.timer",false);
}
static bool firmware_ap_collect_exit(enum lvs_result run,unsigned vector){
 if(firmware_ap.state.host_dirty||!safe())fatal();
 if(run!=LVS_EXIT||firmware_ap.native.entry_status!=1){
  log_text("FMG.AP_RUN result=");log_hex(run);log_text(" entry_status=");log_hex(firmware_ap.native.entry_status);
  return firmware_ap_failure("collect.run",false);
 }
 if(!rd(0x4402,&firmware_ap.last_reason)||!rd(0x6400,&firmware_ap.last_qual)||
    !rd(0x681e,&firmware_ap.last_rip)||firmware_ap.last_reason>>16)
  return firmware_ap_failure("collect.exit_fields",true);
#ifdef SYLE_DEBUG_L1_PF
 if(debug_pf[firmware_ap_id].pending){
  uint64_t v;
  bool ok=rd(0x4408,&v)&&!(v&0x80000000)&&wr(0x4016,0)&&wr(0x4018,0);
  debug_pf[firmware_ap_id].pending=false;
  if(!ok)return firmware_ap_failure("collect.debug_pf",true);
 }
#endif
 if(firmware_ap.gp_pending){
  uint64_t v;
  bool ok=rd(0x4408,&v)&&!(v&0x80000000)&&wr(0x4016,0);
  firmware_ap.gp_pending=false;
  if(!ok)return firmware_ap_failure("collect.gp_receipt",true);
 }
 if(vector){
  uint64_t v;
  if(!rd(0x4408,&v)||!linux_lapic_after(firmware_ap_id,vector,firmware_ap.last_reason,v))
   return firmware_ap_failure("collect.lapic_receipt",true);
 }
#ifdef SYLE_M2_WINDOWS
 /* Accept the injected vector before sampling priority changes made by its handler. */
 if(firmware_ap.native_paging&&!win_sync_paging(&firmware_ap.mode))
  return firmware_ap_failure("collect.sync_paging",true);
 if(firmware_ap.tpr_shadow)firmware_ap.apic.irq.tpr=*firmware_ap.tpr_shadow;
#endif
 return true;
}
static bool firmware_ap_dispatch_entry(void){
 firmware_ap.entries++;
 firmware_ap.native.resume=1;
#ifdef SYLE_M2_NESTED
 if(nested_enabled)nested_current=&nested_contexts[firmware_ap_id];
#endif
#ifdef SYLE_M2_WINDOWS
 uint64_t start=win_profile_start(firmware_ap.last_reason);
#endif
 const char *step="dispatch.exit_handler";
 bool ok=firmware_ap_exit(&step);
#ifdef SYLE_M2_WINDOWS
 win_profile_end(firmware_ap.last_reason,start);
#endif
#ifdef SYLE_M2_NESTED
 nested_current=nested_contexts;
#endif
 return ok||firmware_ap_failure(step,true);
}
static bool firmware_ap_dispatch_burst(bool collected,unsigned vector){
 /* Linux reads HPET, TSC and HPET with interrupts disabled. Preserve that
  * short read sequence on this CPU instead of charging an intervening BSP
  * run slot to the watchdog. Every exit is accounted before another entry. */
 bool ok=false;
#ifdef SYLE_M2_WINDOWS
 uint64_t continuation_start=0;
#endif
#ifdef SYLE_M2_RUNTIME_SMP
 const uint64_t slot_start=active_apic.reference;
#endif
 for(unsigned burst=0;burst<16;burst++){
#ifdef SYLE_M2_RUNTIME_SMP
  if(!firmware_ap_tsc_update())return firmware_ap_failure("burst.update_tsc",false);
  if(firmware_ap.tsc_sequence)firmware_smp.scaled_ap_slots++;
#endif
  ok=(collected||firmware_ap_collect_exit(FW_AP_RUN(),vector))&&firmware_ap_dispatch_entry();
  collected=false;
  vector=0;
#if defined(SYLE_M2_WINDOWS) && defined(SYLE_M2_HOST_PARALLEL)
  if(persistent_reboot||pci.pm.poweroff)break;
#endif
  if(!ok||!firmware_smp.handoff||!firmware_ap.runnable)break;
#ifdef SYLE_M2_NESTED
  /* A KVM timer callback gets back to L2 through a group of register
   * VMREAD/VMWRITE instructions. Do not run a BSP slot after each one. */
  if(nested_enabled&&nested_contexts[firmware_ap_id].vmcs.active&&
     linux_nested_register_exit(firmware_ap.last_reason))continue;
#endif
#ifdef SYLE_M2_WINDOWS
  /* Let the lock owner finish its HPET comparator sequence before serving
   * another AP spin. Recheck its pending interrupts before each entry. */
  bool hpet=firmware_ap.last_reason==48&&(firmware_ap.last_operand>>12)==0xfed00;
  bool high_priority=(firmware_ap.apic.irq.tpr>=0xd0)&&firmware_ap.last_reason!=40&&
                     firmware_ap.last_reason!=52;
  if(burst<7&&(hpet||high_priority)){
   struct lhc_sample sample;
   if(!ap_reference(&sample))return firmware_ap_failure("burst.clock_sample",true);
   active_apic.reference=sample.tsc;
   /* Group exits are dispatched serially. Charge only this AP's
    * continuation, starting when its first follow-up entry is ready. */
   if(!continuation_start)continuation_start=sample.tsc;
   if(sample.tsc-continuation_start>=2500)break; /* 250 us */
   if(!firmware_ap_prepare_entry(&vector))return false;
   continue;
  }
#endif
  if(burst<3&&linux_clock_read_exit(firmware_ap.last_reason))continue;
#ifdef SYLE_M2_RUNTIME_SMP
  /* Let a runnable AP advance past LAPIC EOI and timer rearming in
   * one slot. Yield at PAUSE, preemption, or the host-time/exit budget. */
  if(FW_CPU_COUNT>8&&burst<15&&firmware_ap.last_reason!=40&&firmware_ap.last_reason!=52){
   struct lhc_sample sample;
   if(!ap_reference(&sample))return firmware_ap_failure("burst.clock_sample",true);
   if(sample.tsc-slot_start<1500){
    active_apic.reference=sample.tsc;
    if(!firmware_ap_prepare_entry(&vector))return false;
    continue;
   }
  }
#endif
  break;
 }
 return ok;
}
static bool firmware_ap_sample(void){
 return ft100_sample(&firmware_ap.timer.timer,active_apic.epoch,active_apic.reference,0)==FT100_OK;
}
static bool firmware_ap_step(void){
 if(!clock_sync()||!firmware_ap_sample()||!FW_SWITCH(host.vmcs_page,firmware_ap.page))return false;
#ifdef SYLE_TRACE_L1_LATENCY
 l1_latency_slot(firmware_ap_id,true,false,active_apic.reference);
#endif
 bool ok;
#ifdef SYLE_M2_NESTED
 if(nested_enabled&&nested_contexts[firmware_ap_id].entry.suspended){
  nested_current=&nested_contexts[firmware_ap_id];
  ok=nested_resume_slice();
  nested_current=nested_contexts;
 }else
#endif
 {
  unsigned vector=0;
  ok=firmware_ap_prepare_entry(&vector)&&firmware_ap_dispatch_burst(false,vector);
 }
 if(!FW_SWITCH(firmware_ap.page,host.vmcs_page))fatal();
#ifdef SYLE_TRACE_L1_LATENCY
 if(l1_latency[firmware_ap_id].active){
  struct lhc_sample sample;
  if(!clock_source.sample(clock_source.ctx,&sample))return false;
  l1_latency_slot(firmware_ap_id,false,firmware_ap.runnable,sample.tsc);
 }
#endif
 return ok;
}
#if defined(SYLE_M2_HOST_PARALLEL) && !defined(SYLE_M2_RUNTIME_PARALLEL)
static bool firmware_ap_group(fmp_cpu_mask mask,enum lvs_result *bsp_outcome){
 unsigned vectors[FW_CPU_CAPACITY]={0};
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  if(!(mask&(fmp_cpu_bit(id))))continue;
  firmware_ap_id=id;
  if(!firmware_ap_sample())return firmware_ap_failure("prepare.clock_sample",false);
  if(!FW_SWITCH(host.vmcs_page,firmware_ap.page))return firmware_ap_failure("prepare.switch_vmcs",false);
  bool ok=firmware_ap_prepare_entry(&vectors[id]);
  if(!FW_SWITCH(firmware_ap.page,host.vmcs_page))fatal();
  if(!ok)return false;
 }
 fmp_l1_group_run(mask,bsp_outcome);
 /* Commit every entry's interrupt receipt before dispatching exits that
  * can send an IPI or change another vCPU's interrupt state. */
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  if(!(mask&(fmp_cpu_bit(id))))continue;
  firmware_ap_id=id;
  if(!FW_SWITCH(host.vmcs_page,firmware_ap.page))return firmware_ap_failure("collect.switch_vmcs",false);
  bool ok=firmware_ap_collect_exit(fmp_aps[id-1].run,vectors[id]);
  if(!FW_SWITCH(firmware_ap.page,host.vmcs_page))fatal();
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
    uint64_t a=fmp_aps[id-1].tsc_uncertainty,b=fmp_aps[peer-1].tsc_uncertainty;
    if(vectors[peer]&&a<=UINT64_MAX-b&&
       fmp_overlap(&firmware_aps[id-1].native,&firmware_aps[peer-1].native,a+b))overlap=true;
   }
  }
  win_ipi_profile.groups[accepted]++;
  if(overlap)win_ipi_profile.overlapping++;
 }
#endif
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  if(!(mask&(fmp_cpu_bit(id))))continue;
  firmware_ap_id=id;
  if(!FW_SWITCH(host.vmcs_page,firmware_ap.page))return firmware_ap_failure("dispatch.switch_vmcs",false);
  bool ok=firmware_ap_dispatch_burst(true,0);
  if(!FW_SWITCH(firmware_ap.page,host.vmcs_page))fatal();
  if(!ok)return false;
 }
 firmware_ap_id=1;
 return true;
}
#endif
