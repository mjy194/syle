/* BSP management context. A reference-clock/TSC pair lets offline readers
 * convert even early host setup to milliseconds on the same boot. */
static uint64_t perf_ref_origin;
static unsigned perf_checkpoint;
/* All counters are sampled by the BSP after returning from the guest slice. */
static struct {
 uint64_t start,last_sample,last_dump,last_poll,max_gap,polls,post_until;
 unsigned edges;
 bool visible,black;
} screen_trace;
static bool perf_irq_seen,perf_frame_seen,perf_user_seen;

static void perf_number(const char *key,uint64_t n){
 char buf[21];
 char *p=buf+sizeof buf;
 *--p=0;
 do{*--p=(char)('0'+n%10);n/=10;}while(n);
 log_text(key);log_text(p);
}
static void perf_header(const char *kind,uint64_t ticks){
 log_text("PERF.");log_text(kind);
 perf_number(" gen=",fmg.generation);
 perf_number(" tsc=",ticks);
}
static void perf_mark(const char *stage){
 perf_header("BOOT",fmp_tsc());
 log_text(" stage=");log_text(stage);log_text("\n");
}
/* Only synchronous host initialization stages use this checkpoint. */
static void perf_early_mark(const char *stage){
 perf_mark(stage);
 if(persistent_uses_xhci)syle_xhci_dump_log();
}
/* Sample completed BOT commands. Yield time overlaps the three wire phases. */
static void perf_usb_commands(void){
 static const char *const name[]={"write","sync","log_write","log_sync"};
 if(!persistent_uses_xhci)return;
 for(unsigned op=0;op<USB_BOT_OPERATIONS;op++){
  struct usb_bot_cost c;
  syle_xhci_take_cost(op,&c);
  if(!c.commands)continue;
  perf_header("USB",fmp_tsc());
  log_text(" op=");log_text(name[op]);
  perf_number(" n=",c.commands);perf_number(" bytes=",c.bytes);
  perf_number(" cbw=",c.cbw);perf_number(" data=",c.data);perf_number(" csw=",c.csw);
  perf_number(" yielded=",c.yielded);perf_number(" max=",c.longest);
  perf_number(" tag=",c.slow_tag);perf_number(" slow_bytes=",c.slow_bytes);
  perf_number(" slow_cbw=",c.slow_cbw);perf_number(" slow_data=",c.slow_data);
  if(op==USB_WRITE || op==USB_LOG_WRITE){
   perf_number(" slow_empty_tsc=",c.slow_empty_tsc);
   perf_number(" slow_seen_tsc=",c.slow_seen_tsc);
  }
  if(op==USB_WRITE){
   perf_number(" barrier_write=",c.barrier_write_ticks);perf_number(" read_drain=",c.read_drain_ticks);
  }
  perf_number(" errors=",c.failures);log_text("\n");
 }
}
/* One snapshot per guest generation. Keep its original text available if
 * the rolling USB log outlives the first copy. */
extern uint64_t krnl_log_base(void);
extern const char *krnl_log_buffer(size_t *);
static struct {
 uint64_t exits,nested_runs,since,log_position;
 char record[49152];
} bsp_watch;

/* All writers are on the management BSP, after remote vCPUs have stopped.
 * Keep a bounded history in RAM. A parked CPU can see the same vector
 * asserted thousands of times before its priority becomes eligible. */
struct bsp_event {
 const char *kind;
 uint64_t tsc,rip;
 unsigned vector,source,tpr;
};
enum { BSP_HISTORY=16 };
static struct {
 struct bsp_event recent[BSP_HISTORY],before[BSP_HISTORY],after[BSP_HISTORY];
 struct bsp_event priority,at_hlt_priority,hlt,wake,wake_origin,priority_after_wake,origin[256];
 unsigned next,count,before_count,after_count,published;
 unsigned d1_wake_samples;
 bool parked,reported,wake_published,priority_published;
} irq_trace;

static struct bsp_event bsp_event(const char *kind,unsigned vector,unsigned source,uint64_t rip){
 return (struct bsp_event){kind,fmp_tsc(),rip,vector,source,active_apic.device.apic.irq.tpr};
}
static void perf_remember(struct bsp_event e){
 irq_trace.recent[irq_trace.next]=e;
 irq_trace.next=(irq_trace.next+1)%BSP_HISTORY;
 if(irq_trace.count<BSP_HISTORY)irq_trace.count++;
 if(irq_trace.parked&&irq_trace.after_count<BSP_HISTORY)
  irq_trace.after[irq_trace.after_count++]=e;
}
static void perf_irq_event(const char *kind,unsigned vector,unsigned source,uint64_t rip){
 struct bsp_event e=bsp_event(kind,vector,source,rip);
 perf_remember(e);
}
static void perf_wake(unsigned vector){
 if(!irq_trace.parked)return;
 irq_trace.wake_origin=irq_trace.origin[vector];
 irq_trace.wake=bsp_event("wake",vector,0,halt_state.resume_rip);
 /* Distinguish D1 already queued at HLT from a later arrival. Record the priority
  * saved at HLT rather than the priority inside the interrupt handler. */
 const struct bsp_event *priority=&irq_trace.at_hlt_priority;
 if(vector==0xd1&&irq_trace.wake_origin.kind&&priority->source>=0xd0&&priority->tpr==0&&irq_trace.hlt.tpr==0){
  unsigned sample=priority->kind==bsp_clock_readback?2u:1u;
  if(irq_trace.wake_origin.tsc<=irq_trace.hlt.tsc)sample<<=2;
  if(!(irq_trace.d1_wake_samples&sample)){
   irq_trace.d1_wake_samples|=sample;
   perf_header("D1_WAKE",irq_trace.wake.tsc);
   log_text(" readback=");log_text(priority->kind);
   perf_number(" old_tpr=",priority->source);perf_number(" hlt_tpr=",irq_trace.hlt.tpr);
   perf_number(" priority_tsc=",priority->tsc);perf_number(" hlt_tsc=",irq_trace.hlt.tsc);
   perf_number(" queued_tsc=",irq_trace.wake_origin.tsc);perf_number(" vector=",vector);
   log_text("\n");
  }
 }
 irq_trace.parked=false;
}
static void perf_queue(const char *kind,unsigned vector,unsigned source){
 struct bsp_event e=bsp_event(kind,vector,source,0);
 const struct bsp_event *prev=&irq_trace.origin[vector];
 bool repeated=irq_trace.parked&&prev->tsc>=irq_trace.hlt.tsc&&
               prev->kind==kind&&prev->source==source&&prev->tpr==e.tpr;
 irq_trace.origin[vector]=e;
 if(!repeated)perf_remember(e);
}
static void perf_priority(const char *kind,unsigned before,unsigned after,uint64_t rip){
 if(before==after)return;
 if(!rip&&!rd(0x681e,&rip))rip=0;
 struct bsp_event e=bsp_event(kind,0,before,rip);
 e.tpr=after;
 if(irq_trace.reported&&irq_trace.wake.kind&&!irq_trace.priority_after_wake.kind)
  irq_trace.priority_after_wake=e;
 irq_trace.priority=e;
 perf_remember(e);
}
static void perf_hlt(uint64_t rip,uint64_t flags){
 if(irq_trace.reported)return;
 irq_trace.hlt=bsp_event("hlt",0,flags,rip);
 irq_trace.at_hlt_priority=irq_trace.priority;
 irq_trace.before_count=irq_trace.count;
 for(unsigned i=0;i<irq_trace.count;i++)
  irq_trace.before[i]=irq_trace.recent[(irq_trace.next+BSP_HISTORY-irq_trace.count+i)%BSP_HISTORY];
 irq_trace.after_count=0;
 irq_trace.wake=(struct bsp_event){0};
 irq_trace.parked=true;
}

static void perf_print_event(const char *phase,const struct bsp_event *e){
 if(!e->kind)return;
 perf_header("BSP_IRQ",e->tsc);
 log_text(" phase=");log_text(phase);log_text(" event=");log_text(e->kind);
 perf_number(" vector=",e->vector);
 perf_number(" detail=",e->source); /* sender CPU, pin, old TPR, or HLT RFLAGS */
 perf_number(" tpr=",e->tpr);perf_number(" cr8=",e->tpr>>4);
 perf_number(" rip=",e->rip);log_text("\n");
}
static bool perf_irq_followup(void){
 bool changed=false;
 while(irq_trace.published<irq_trace.after_count){
  perf_print_event("after",&irq_trace.after[irq_trace.published++]);
  changed=true;
 }
 if(irq_trace.wake.kind&&!irq_trace.wake_published){
  perf_print_event("wake_source",&irq_trace.wake_origin);
  perf_print_event("wake",&irq_trace.wake);
  irq_trace.wake_published=true;
  changed=true;
 }
 if(irq_trace.priority_after_wake.kind&&!irq_trace.priority_published){
  perf_print_event("after_wake",&irq_trace.priority_after_wake);
  irq_trace.priority_published=true;
  changed=true;
 }
 return changed;
}
static void perf_vmcs_field(const char *key,uint32_t field){
 uint64_t value;
 if(rd(field,&value))perf_number(key,value);
 else{log_text(key);log_text("unavailable");}
}
static bool perf_bsp_watch(uint64_t ref){
 if(bsp_watch.record[0]){
  if(krnl_log_base()<=bsp_watch.log_position)return irq_trace.reported&&perf_irq_followup();
  size_t len;
  krnl_log_buffer(&len);
  bsp_watch.log_position=krnl_log_base()+len;
  log_text(bsp_watch.record);
  return true;
 }
 if(!bsp_watch.since||fmg_observed!=bsp_watch.exits||bsp_nested_runs!=bsp_watch.nested_runs){
  bsp_watch.exits=fmg_observed;
  bsp_watch.nested_runs=bsp_nested_runs;
  bsp_watch.since=ref;
  return false;
 }
 /* Use host time even when a scheduler branch skips the virtual clock. */
 struct lhc_sample now;
 if(!clock_source.sample(clock_source.ctx,&now)||now.epoch!=active_apic.epoch||
    now.tsc<bsp_watch.since||now.tsc-bsp_watch.since<UINT64_C(50000000))return false;
 size_t len;
 krnl_log_buffer(&len);
 bsp_watch.log_position=krnl_log_base()+len;
 perf_header("BSP_STALL",fmp_tsc());
 perf_number(" idle100ns=",now.tsc-bsp_watch.since);
 log_text(" branch=");log_text(bsp_branch);
 perf_number(" exits=",fmg_observed);perf_number(" last_exit=",fmg_reason);
 perf_number(" halted=",halt_state.halted);
#ifdef SYLE_M2_RUNTIME_SMP
 perf_number(" parked=",firmware_bsp_halted);
#endif
 perf_vmcs_field(" rip=",0x681e);perf_vmcs_field(" rflags=",0x6820);
 perf_vmcs_field(" activity=",0x4826);perf_vmcs_field(" blocking=",0x4824);
 perf_vmcs_field(" entry_event=",0x4016);
#ifdef SYLE_M2_NESTED
 if(nested_enabled&&nested_contexts[0].entry.suspended){
  perf_number(" nested_halted=",nested_contexts[0].entry.halted);
  perf_number(" nested_if=",nested_contexts[0].entry.halt_if);
  /* The normal VMCS is L1's. Read the parked L2 RIP separately. */
  if(FW_SWITCH(host.vmcs_page,nested_contexts[0].cpu.page)){
   perf_vmcs_field(" l2_rip=",0x681e);
   if(!FW_SWITCH(nested_contexts[0].cpu.page,host.vmcs_page))fatal();
  }else log_text(" l2_rip=unavailable");
 }
#endif
 const struct guest_apic *apic=&active_apic.device.apic;
#ifdef SYLE_M2_DUAL_VCPU
 if(firmware_smp.handoff)apic=&firmware_smp.bsp_linux;
#endif
 if(windows_irq.active)apic=&windows_irq.lapic;
 uint8_t vector=0;
 bool eligible=guest_apic_select(apic,&vector);
 perf_number(" lapic_eligible=",eligible);perf_number(" vector=",vector);
 perf_number(" nmi=",apic->nmi_pending);perf_number(" tpr=",apic->irq.tpr);
 perf_number(" ppr=",lapic_ppr(&apic->irq));perf_number(" svr=",apic->irq.svr);
 for(unsigned i=0;i<8;i++)perf_number(i?",":" irr_lo_to_hi=",apic->irq.irr[i]);
 for(unsigned i=0;i<8;i++)perf_number(i?",":" isr_lo_to_hi=",apic->irq.isr[i]);
 perf_number(" timer_armed=",apic->timer.armed);perf_number(" timer_lvt=",apic->timer.lvt);
 perf_number(" pic_irr=",disk_legacy.master.irr);perf_number(" pic_imr=",disk_legacy.master.imr);
 perf_number(" pic_window=",disk_pic_window);
 log_text("\n");
 if(irq_trace.hlt.kind&&irq_trace.parked){
  irq_trace.reported=true;
#ifdef SYLE_TRACE_E1_CR8
  uint64_t e1_sp;
  if(e1_trace.sequence&&rd(0x681c,&e1_sp))
   e1_report(e1_trace.active?"stall_before_return":"stall_after_return",irq_trace.hlt.rip,e1_sp);
#endif
  perf_print_event("last_priority",&irq_trace.at_hlt_priority);
  for(unsigned i=0;i<irq_trace.before_count;i++)perf_print_event("before",&irq_trace.before[i]);
  perf_print_event("halt",&irq_trace.hlt);
  /* Fetch once, while the BSP still owns the halted address space. */
  if(irq_trace.hlt.rip>=14){
   uint8_t bytes[15];
   unsigned count=io_instruction_fetch(irq_trace.hlt.rip-14,bytes);
   perf_header("HLT_CODE",fmp_tsc());perf_number(" start=",irq_trace.hlt.rip-14);
   perf_vmcs_field(" cr3=",0x6802);perf_vmcs_field(" rsp=",0x681c);
   log_text(" bytes=");
   for(unsigned i=0;i<count;i++){
    const char *digits="0123456789abcdef";
    char pair[]={digits[bytes[i]>>4],digits[bytes[i]&15],0};log_text(pair);
   }
   log_text("\n");
  }
  for(unsigned v=16;v<256;v++)
   if(apic->irq.irr[v/32]&(UINT32_C(1)<<(v%32)))perf_print_event("pending",&irq_trace.origin[v]);
  perf_irq_followup();
 }
 const char *buf=krnl_log_buffer(&len);
 size_t offset=bsp_watch.log_position-krnl_log_base();
 if(offset<len&&len-offset<sizeof bsp_watch.record){
  __builtin_memcpy(bsp_watch.record,buf+offset,len-offset);
  bsp_watch.record[len-offset]=0;
 }
 return true;
}
#ifdef SYLE_TRACE_DISPLAY
#include "firmware_display_trace.inc"
#endif
static void perf_begin(void){
#ifdef SYLE_TRACE_DISPLAY
 display_system_root=display_pdo=0;
#endif
 bsp_watch=(__typeof__(bsp_watch)){0};
#ifdef SYLE_TRACE_E1_CR8
 e1_trace=(__typeof__(e1_trace)){0};
#endif
 irq_trace=(__typeof__(irq_trace)){0};
 bsp_branch="start";bsp_nested_runs=0;
 screen_trace=(__typeof__(screen_trace)){0};
 perf_checkpoint=0;
 perf_irq_seen=false;perf_frame_seen=false;perf_user_seen=false;
 perf_disk_ticks=0;perf_disk_max=0;
 perf_early_mark("vm_create");
}
/* Emit a five-second history; persist promptly at screen edges, then take
 * one-second samples for ten seconds. Count lit pixels in the guest source
 * image, not the border added by the host or the physical panel output. */
static bool perf_screen(const struct fdp_stats *d,uint64_t ref){
 const uint64_t second=10000000;
 if(!screen_trace.polls)screen_trace.start=ref;
 bool long_session=ref-screen_trace.start>1800*second;
 if(screen_trace.polls&&ref-screen_trace.last_poll>screen_trace.max_gap)
  screen_trace.max_gap=ref-screen_trace.last_poll;
 screen_trace.polls++;
 screen_trace.last_poll=ref;
 bool black=d->frames&&d->lit_pixels<=d->frame_pixels/1000;
 const char *event="heartbeat";
 bool edge=d->frames&&screen_trace.visible&&black!=screen_trace.black&&screen_trace.edges<24;
 if(d->frames&&!black)screen_trace.visible=true;
 screen_trace.black=black;
 if(edge){
  event=black?"black":"visible";
  screen_trace.edges++;
  screen_trace.post_until=ref+10*second;
 }
 bool post=ref<screen_trace.post_until;
 unsigned interval=post?1:(long_session?60:5);
 if(!edge&&screen_trace.last_sample&&ref-screen_trace.last_sample<interval*second)return false;
 screen_trace.last_sample=ref;
 perf_header("SCREEN",fmp_tsc());
 log_text(" event=");log_text(event);
 perf_number(" ref100ns=",ref);
 perf_number(" polls=",screen_trace.polls);perf_number(" gap100ns=",screen_trace.max_gap);
 perf_number(" frames=",d->frames);perf_number(" lit=",d->lit_pixels);perf_number(" pixels=",d->frame_pixels);
 perf_number(" ramfb_gpa=",fwcfg.graphics.config.address);
 perf_number(" ramfb_gen=",fwcfg.graphics.configurations);
 perf_number(" sampled_gpa=",d->source_gpa);
 perf_number(" sampled_gen=",d->source_generation);
 perf_number(" rgb_hash=",d->last_hash);
#ifdef SYLE_TRACE_DISPLAY
 perf_windows_display();
#endif
 perf_number(" exits=",fmg_observed);
 perf_number(" key_ready=",win_ps2.key_ready);perf_number(" key_reads=",win_ps2.key_reads);
 perf_number(" last_key_ref=",win_ps2.last_key_ref);
 perf_number(" read_ticks=",disk_state.read_ticks);perf_number(" write_ticks=",disk_state.write_ticks);
 perf_number(" flush_ticks=",disk_state.flush_ticks);
 if(persistent_uses_xhci)perf_number(" usb_writes=",syle_xhci_write_commands());
 log_text("\n");
 perf_usb_commands();
 screen_trace.max_gap=0;
 /* Limit USB log writes on rapidly flickering or recovering screens. */
 return !screen_trace.last_dump || ref-screen_trace.last_dump>=30*second ||
        ((edge||post)&&ref-screen_trace.last_dump>=2*second);
}
static void perf_poll(void){
 static const unsigned seconds[]={0,1,5,15,30,60,120,300,600,1200};

 struct fdp_stats display=firmware_display_stats();
 if(!perf_irq_seen&&windows_irq.active){perf_irq_seen=true;perf_mark("windows_irq");}
 if(!perf_frame_seen&&display.frames){perf_frame_seen=true;perf_mark("first_scanout");}
 if(!perf_user_seen&&(win_user_cpuid_seen||win_user_pause_seen)){perf_user_seen=true;perf_mark("user_mode_exit");}
 uint64_t ref=active_apic.reference;
 bool dump=perf_screen(&display,ref);
 if(perf_bsp_watch(ref))dump=true;
 if(usb_checkpoint_failed){screen_trace.last_dump=0;usb_checkpoint_failed=false;}
 if(!perf_checkpoint)perf_ref_origin=ref;
 if(perf_checkpoint>=sizeof seconds/sizeof seconds[0]||
    ref-perf_ref_origin<(uint64_t)seconds[perf_checkpoint]*10000000)goto persist;
 perf_checkpoint++;
 struct lhc_sample sample;
 if(clock_source.sample(clock_source.ctx,&sample)&&sample.epoch==active_apic.epoch)ref=sample.tsc;
 uint64_t ticks=fmp_tsc();
 uint64_t wait_ticks=0;
 for(unsigned i=0;i<=FMP_RUN;i++)wait_ticks+=win_wait[i].ticks;
 perf_header("SAMPLE",ticks);
 perf_number(" ref100ns=",ref);
 perf_number(" vcpus=",FW_CPU_COUNT);
 perf_number(" bsp_exits=",fmg_observed);
#ifdef SYLE_TRACE_E1_CR8
 perf_vmcs_field(" bsp_ip=",0x681e);
 perf_number(" e1_sequence=",e1_trace.sequence);
 perf_number(" e1_active=",e1_trace.active);
 perf_number(" e1_steps=",e1_trace.steps);
#endif
 perf_number(" bsp_guest_ticks=",win_round[0].guest);
 perf_number(" ap_wait_ticks=",wait_ticks);
 perf_number(" reads=",disk_state.reads);
 perf_number(" writes=",disk_state.writes);
 perf_number(" writeback=",disk_state.backend.writeback);
 perf_number(" flushes=",disk_state.flushes);
 perf_number(" disk_ticks=",perf_disk_ticks);
 perf_number(" max_notify_ticks=",perf_disk_max);
 perf_number(" frames=",display.frames);
 perf_number(" draw_ticks=",display.present_ticks);
 log_text("\n");
 dump=true;
persist:
 if(dump){
  if(persistent_uses_xhci)usb_checkpoint_pending=true;
  screen_trace.last_dump=active_apic.reference;
 }
}
