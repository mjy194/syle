#include "vcpu/pit2_io.h"
#include "vcpu/uart_runtime_io.h"
#include "vcpu/pic_mask_io.h"
#include "vcpu/legacy_io.h"
#ifdef MG_HOST_CLOCK_TSC_FREQ
#ifndef MG_HOST_CLOCK
#error "virtual TSC frequency requires admitted host-clock profile"
#endif
#include "linux_host_tsc_cpuid.h"
#endif
#include "linux_guest_dispatch.h"
#include "linux_user_pf.h"
#include "linux_i8042_absent.h"
#include "linux_pic04_idle.h"
#include "linux_guest_manager.h"
#include "linux_guest_snapshot.h"
#include "linux_cpu_commit.h"
#include "linux_vcpu_cr.h"
#include "../hvpp/vm/vcpu/gs_msr.h"
#include "linux_efer_commit.h"
#include "../hvpp/vm/vcpu/msr_bank.h"
#include "linux_guest_irq_glue.h"
#include "linux_disabled_apic.h"
#include "linux_invlpg.h"
#include "../hvpp/vm/vcpu/sysenter_msr.h"
#include "linux_pause.h"
#include "linux_idle_pit.h"
#include "linux_feature_control.h"
#include "linux_misc_features.h"
bool lgd_apic_now(void*p,uint64_t*out){
 struct lgd_context*d=p;if(!d||!out||d->failed||d->ticks>UINT64_MAX/1000||
 (d->clock_staged&&(!d->busy||(!d->idle_staged?d->staged_tick!=d->ticks+1:(!d->config.legacy_idle_advance||!(d->config.legacy_pic_enabled||d->config.legacy_pic04_enabled)||d->staged_tick<=d->ticks||d->staged_tick-d->ticks>65536))||d->staged_tick>UINT64_MAX/1000)))return false;
 *out=(d->clock_staged?d->staged_tick:d->ticks)*1000;return true;
}
static bool canonical(uint64_t x){return (x>>47)==0||(x>>47)==0x1ffff;}
static bool rd(struct lgs_session*s,uint32_t f,uint64_t*v){return s->platform.read_field(s->platform.ctx,f,v);}
static bool wr(struct lgs_session*s,uint32_t f,uint64_t v){return s->hop.vmwrite(s->hop.context,f,v);}
static bool sr(void*p,uint32_t f,uint64_t*v){return rd(p,f,v);}
static bool sw(void*p,uint32_t f,uint64_t v){return wr(p,f,v);}
static bool clear_event(struct lgs_session*s){return wr(s,0x4016,0)&&wr(s,0x4018,0)&&wr(s,0x401a,0);}
static bool consume(struct lgd_context*d,struct lgs_session*s,uint64_t reason,uint64_t rip,uint64_t vector,uint64_t event){
 enum lhp_state high=d->high;struct lpfg_state next;struct lnp_state demand=d->demand_pf;struct lgp_state gp=d->msr_gp;struct lbp_state bp=d->bp;
 if(bp.pending){
  if(gp.pending||d->pf.pending||demand.pending||high==LHP_PENDING||!lbp_observe(&bp,reason,vector,event,&bp))return false;
  event=0;
 }
 if(gp.pending){
  if(d->pf.pending||demand.pending||high==LHP_PENDING||!lgp_observe(&gp,reason,vector,event,&gp))return false;
  event=0;
 }
 if(demand.pending){
  if(d->pf.pending||high==LHP_PENDING)return false;
  if(reason==0){
   struct lnp_pf_receipt r={.reason=reason,.vector=vector,.event=event};
   if(!rd(s,0x4404,&r.info)||!rd(s,0x4406,&r.error)||
      !rd(s,0x4018,&r.entry_error)||!rd(s,0x401a,&r.entry_length)||
      !lnp_observe_pf(&demand,&r,&demand))return false;
  }else if(!lnp_observe(&demand,reason,vector,event,&demand))return false;
  event=0;
 }
 if(high==LHP_PENDING){
  if(d->pf.pending||!lhp_consume(high,reason,vector,event,&high))return false;
  event=0;
 }
 if(!lpfg_observe(&d->pf,reason,rip,vector,event,&next)||!clear_event(s))return false;
 d->high=high;d->pf=next;d->demand_pf=demand;d->msr_gp=gp;d->bp=bp;return true;
}
static bool cr(struct lgs_session*s,uint64_t rip,uint64_t q,unsigned len){
 struct lvc_state v={.rip=rip};struct lvc_change c;
 for(unsigned i=0;i<15;i++)v.gpr[i]=s->native.gpr[i];
 if(!rd(s,0x681c,&v.rsp)||!rd(s,0x6800,&v.cr0)||!rd(s,0x6802,&v.cr3)||
    !rd(s,0x6804,&v.cr4)||!rd(s,0x6004,&v.cr0_shadow)||!rd(s,0x6006,&v.cr4_shadow))return false;
 const struct lvp_caps*p=&s->host.caps;
 struct lvc_limits l={p->cr0_fixed0,p->cr0_fixed1,p->cr4_fixed0,p->cr4_fixed1,LGM_RAM_SIZE};
 if(!lvc_emulate(&v,&l,q,len,&c))return false;
 if((c.changed&LVC_CR0)&&(!wr(s,0x6800,c.next.cr0)||!wr(s,0x6004,c.next.cr0_shadow)))return false;
 if((c.changed&LVC_CR3)&&!wr(s,0x6802,c.next.cr3))return false;
 if((c.changed&LVC_CR4)&&(!wr(s,0x6804,c.next.cr4)||!wr(s,0x6006,c.next.cr4_shadow)))return false;
 if((c.changed&LVC_RSP)&&!wr(s,0x681c,c.next.rsp))return false;
 if(!s->hop.invept(s->hop.context,s->memory.eptp)||!wr(s,0x681e,c.next.rip))return false;
 for(unsigned i=0;i<15;i++)s->native.gpr[i]=c.next.gpr[i];
 return true;
}
static bool pf(struct lgd_context*d,struct lgs_session*s,uint64_t reason,uint64_t rip,uint64_t q){
 if(!d->config.fixed_input_verified)return false;
 if(d->pf.closed&&d->high==LHP_CONSUMED){uint64_t cs;if(!rd(s,0x0802,&cs))return false;return (cs&3)==3?lup_inject(&d->demand_pf,s):lnp_inject(&d->demand_pf,s);}
 if(d->pf.closed){
  struct lhp_snapshot snap;
  return lgds_high(s,reason,rip,q,0,0,&snap)&&lhp_accept(d->high,&d->pf,&snap)&&
   lhp_commit(&d->high,&s->native.cr2,&s->native.resume,q,s->hop.context,s->hop.vmwrite);
 }
 struct lve_pf_exit e={.reason=reason,.rip=rip,.qualification=q};
 struct lve_pf_entry inject;struct lpfg_state next;uint64_t activity,cr3;
 if(!rd(s,0x4404,&e.interruption_info)||!rd(s,0x4406,&e.interruption_error)||
    !rd(s,0x4824,&e.interruptibility)||!rd(s,0x4826,&activity)||!rd(s,0x6818,&e.idt_base)||
    !rd(s,0x4812,&e.idt_limit)||!rd(s,0x6802,&cr3)||!lpfg_inject(&d->pf,&e,cr3,activity,&next,&inject))return false;
 if(!wr(s,0x4018,inject.error)||!wr(s,0x401a,inject.instruction_length)||!wr(s,0x4016,inject.info))return false;
 s->native.cr2=inject.cr2;d->pf=next;return true;
}
static bool msr(struct lgd_context*d,struct lgs_session*s,uint64_t reason,uint64_t rip,unsigned len){
 uint32_t id=(uint32_t)s->native.gpr[2];uint64_t base;
 if(id==0xce&&reason==31)return lgp_inject(&d->msr_gp,s);
 if(id==0x140)return lmf_apply(d->activation.kind,&d->config.cpu,s->native.gpr,rip,0,reason,len,s->hop.context,s->hop.vmwrite);
 if(id==0x3a)return lfc_read(d->activation.kind,&d->config.cpu,s->native.gpr,rip,0,reason,len,s->hop.context,s->hop.vmwrite);
 if(id==0x8b)return lmc_msr(&d->microcode,s->native.gpr,rip,0,reason,len,s->hop.context,s->hop.vmwrite);
 if(id==0xc0000101u)return rd(s,0x6810,&base)&&lgsc_apply(s->native.gpr,rip,base,0,reason,len,s->hop.context,s->hop.vmwrite);
 struct lvp_cpuid_result basic,ext;
 if(!lcp_query(d->activation.kind,&d->config.cpu,1,0,&basic)||!lcp_query(d->activation.kind,&d->config.cpu,0x80000001,0,&ext))return false;
 if(d->config.apic.transactions&&(id==0x1b||(id>=0x800&&id<=0x8ff)))
  return lad_msr(&d->config.apic,s,basic.c,basic.d)>=LAMS_COMMITTED;
 if(id>=0x174&&id<=0x176)return lse_apply(s->native.gpr,rip,0,reason,len,basic.d,ext.d,s->platform.ctx,s->platform.read_field,s->hop.context,s->hop.vmwrite);
 if(id==0x1b)return lda_read(d->activation.kind,basic.c,basic.d,s->native.gpr,rip,0,reason,len,s->hop.context,s->hop.vmwrite);
 if(id==0xc0000080u){
  struct lefer_env e={.eptp=s->memory.eptp,.ext_edx=ext.d};
  return rd(s,0x2806,&e.efer)&&rd(s,0x6800,&e.cr0)&&rd(s,0x6804,&e.cr4)&&rd(s,0x4012,&e.entry)&&
   lefer_apply(s->native.gpr,rip,0,reason,len,&e,s->hop.context,s->hop.vmwrite,s->hop.invept);
 }
 if(!rd(s,0x680e,&base))return false;
 return lmbr_apply(s->native.gpr,rip,0,reason,len,basic.d,ext.d,base,&s->state,s->hop.context,s->hop.vmwrite);
}
#ifdef MG_HOST_CLOCK
static bool clock_sync(struct lgd_context*d,bool stop){
 if(!d->config.host_clock)return true;
 if(!lhcr_sync(&d->host_clock,&d->pic04,d->config.host_clock,stop)){d->failed=true;return false;}
 d->ticks=d->host_clock.tick;return true;
}
bool lgd_clock_start(void*p){
 struct lgd_context*d=p;if(!d||!d->ready||d->failed||d->busy||d->entry_inflight)return false;
 #ifdef MG_HOST_CLOCK_DIAG
 bool was_running=d->host_clock.running;
#endif
 if(!lhcr_start(&d->host_clock,d->config.host_clock)){d->failed=true;return false;}
#ifdef MG_HOST_CLOCK_DIAG
 if(!was_running){extern void log_text(const char*);extern void log_hex(uint64_t);
  log_text("\nHOST_CLOCK.START ticks=");log_hex(d->host_clock.tick);}
#endif
 return true;
}
bool lgd_clock_stop(void*p){
 struct lgd_context*d=p;if(!d||d->busy||d->entry_inflight)return false;
 /* A failed clock cannot authorize another entry. Teardown must still work. */
 if(d->failed){d->host_clock.running=false;return true;}
 if(!clock_sync(d,true))return false;
#ifdef MG_HOST_CLOCK_DIAG
 extern void log_text(const char*);extern void log_hex(uint64_t);
 log_text("\nHOST_CLOCK.STOP ticks=");log_hex(d->ticks);
 log_text(" pit_edges=");log_hex(d->pic04.timer.edges);
 log_text(" irq0_accepted=");log_hex(d->clock_irq0_count);
 log_text(" irq0_entry_gap_min_ticks=");log_hex(d->clock_irq0_min);
 log_text(" irq0_entry_gap_max_ticks=");log_hex(d->clock_irq0_max);log_text("\n");
#endif
 return true;
}
#endif
bool lgd_dispatch(void*p,struct lgs_session*s,uint32_t supplied){
 struct lgd_context*d=p;
 if(!d||!d->configured||!d->ready||d->failed||d->busy||d->entry_inflight)return false;
 d->diagnostic_stage=LGD_STAGE_CONTEXT;
 d->busy=true;bool ok=false;
#ifdef MG_HOST_CLOCK
 struct lhc_clock host_clock_staged={0};
#endif
 struct pt0 staged={0};struct pcp ports={0};struct lpd_domain domain={0};unsigned idle_reason=0;
 if(!s||!s->prepared||s->failed||!s->state.ready||!s->state.guest_valid||s->state.host_dirty||
    !s->platform.read_field||!s->hop.vmwrite||!s->hop.invept||(d->session&&d->session!=s)||
    d->exits>=d->config.max_exits)goto done;
 if(d->config.apic.transactions&&(!d->activation.active||d->activation.failed||d->activation.session!=s))goto done;
 d->session=s;d->exits++;
 /* The final allowed observed exit is terminal: no event preparation,
  * emulation or true return that could authorize entry N+1. */
 if(d->exits==d->config.max_exits||d->ticks>=UINT64_MAX/1000||d->clock_staged)goto done;
 d->staged_tick=d->ticks+1;
#ifdef MG_HOST_CLOCK
 if(d->config.host_clock){
  if(!lhcr_stage(&d->host_clock,d->config.host_clock,&host_clock_staged))goto done;
  d->staged_tick=host_clock_staged.tick;
 }
#endif
 d->clock_staged=true;
 if(d->config.legacy_pic04_enabled){
  if(!d->pic04_run.ready||d->pic04_run.failed||d->pic04_run.inflight)goto done;
  domain=d->pic04;lpd_bind(&domain);if(!lpd_sync(&domain))goto done;
 }
 if(d->config.legacy_pic_enabled){
  if(!d->legacy_initialized||d->legacy.failed||d->legacy.inflight)goto done;
  staged=d->legacy.timer;ports=d->ports;ports.master=&staged.pic;

 }
 d->diagnostic_stage=LGD_STAGE_EXIT;
 uint64_t reason,rip,q,len,cs,vector,event;
 if(!rd(s,0x4402,&reason)||reason!=supplied||reason>UINT16_MAX||!rd(s,0x681e,&rip)||
    !canonical(rip)||!rd(s,0x6400,&q)||!rd(s,0x440c,&len)||!rd(s,0x0802,&cs)||((cs&3)&&!((cs&3)==3&&(reason==0||reason==7||reason==10||reason==16||reason==52)))||
    !rd(s,0x4408,&vector)||vector||!rd(s,0x4016,&event))goto done;
 /* CPL3 permits only nonprivileged/async exits, never CR/MSR/I/O/HLT.
  * RDTSC must preserve CR4.TSD semantics; unsupported #GP remains fail-stop.
  * Do this before consuming events or touching any device state. */
 if((cs&3)==3&&reason==16){uint64_t cr4;
  if(!rd(s,0x6804,&cr4)||(cr4&4))goto done;
 }
 d->diagnostic_stage=LGD_STAGE_CLOCK;
 if(reason==52&&d->config.legacy_idle_advance&&!d->config.legacy_pic04_enabled){
  struct lip_idle g={.reason=reason,.event=event,.vector=vector,
   .owner=d->pf.pending||d->demand_pf.pending||d->msr_gp.pending||d->bp.pending||d->high==LHP_PENDING||d->legacy.timer.pic.reserved||d->legacy.irq.event.phase!=LEI_IDLE};
  if(!rd(s,0x4826,&g.activity)||!rd(s,0x6820,&g.flags)||!rd(s,0x4824,&g.blocking)||!rd(s,0x4018,&g.error)||!rd(s,0x401a,&g.length)||!lip_plan(&staged,d->ticks,&g,&d->staged_tick))goto done;
  d->idle_staged=d->staged_tick!=d->ticks+1;
 }
 if(reason==52&&d->config.legacy_idle_advance&&d->config.legacy_pic04_enabled){
  struct lip_idle g={.reason=reason,.event=event,.vector=vector,
   .owner=d->pf.pending||d->demand_pf.pending||d->msr_gp.pending||d->bp.pending||d->high==LHP_PENDING||domain.master.reserved.serial||d->pic04_run.irq.event.phase!=LEI_IDLE};
  if(!rd(s,0x4826,&g.activity)||!rd(s,0x6820,&g.flags)||!rd(s,0x4824,&g.blocking)||!rd(s,0x4018,&g.error)||!rd(s,0x401a,&g.length)||!lpi_plan(&domain,d->ticks,&g,&d->staged_tick,&idle_reason))goto done;
  d->idle_staged=d->staged_tick!=d->ticks+1;
 }
 if(d->config.legacy_pic04_enabled&&!lpd_tick(&domain,d->staged_tick))goto done;
 if(d->config.legacy_pic_enabled&&!pt0_tick(&staged,d->staged_tick))goto done;
 d->diagnostic_stage=LGD_STAGE_RECEIPT;
 if(!consume(d,s,reason,rip,vector,event))goto done;
 d->diagnostic_stage=LGD_STAGE_ROUTE;
 /* One bounded logical-level retry; never repeat committed RX/TX/guest I/O.
  * IRQ_PENDING remains dirty and does not claim external IRQ delivery. */
 if(!d->config.legacy_pic04_enabled&&d->uart.irq_dirty&&lurt_retry_irq(&d->uart)==LURT_REJECTED)goto done;
 /* Timer yield consumes pending events but never advances guest RIP. */
 if(reason==52){ok=true;goto done;}
 if(reason==0){d->diagnostic_stage=LGD_STAGE_PF;uint64_t info;if(!rd(s,0x4404,&info))goto done;
#ifdef MG_NATIVE_GUEST_PF
  /* Native profile must never silently fall back to diagnostic PF injection. */
  if(info==UINT64_C(0x80000b0e))goto done;
#endif
  ok=info==0x80000603?lbp_inject(&d->bp,s):pf(d,s,reason,rip,q);goto done;}
 if(reason==48&&d->config.apic.transactions){
  struct lvp_cpuid_result cp;
  ok=lcp_query(d->activation.kind,&d->config.cpu,1,0,&cp)&&lad_mmio(&d->config.apic,s,cp.d)>=LAMS_COMMITTED;
  goto done;
 }
 if(len>15)goto done;
 switch(reason){
 case 12:ok=(d->config.legacy_pic_enabled||d->config.legacy_pic04_enabled)&&gw_halt(s,sr,sw);break;
 case 7:ok=(d->config.legacy_pic_enabled||d->config.legacy_pic04_enabled)&&gw_window_exit(s,sr,sw,d->config.legacy_pic04_enabled?d->pic04_run.must_one:d->legacy.must_one,d->config.legacy_pic04_enabled?d->pic04_run.allowed_one:d->legacy.allowed_one);break;
 case 14:ok=linv_apply(s,rip,q,(unsigned)len);break;
 case 40:ok=lpause_apply(s,rip,(unsigned)len);break;
 case 29:ok=ldd_apply(&d->debug_disabled,s,rip,q,(unsigned)len);break;
 case 28:ok=cr(s,rip,q,(unsigned)len);break;
 case 10:{uint32_t leaf=(uint32_t)s->native.gpr[0];
  #ifdef MG_HOST_CLOCK_TSC_FREQ
  if(d->config.host_clock)ok=lht_apply(&d->config.cpu,s->native.gpr,rip,(unsigned)(cs&3),reason,(unsigned)len,s->hop.context,s->hop.vmwrite);
  else
#endif
  ok=lcp_apply(d->activation.kind,&d->config.cpu,s->native.gpr,rip,(unsigned)(cs&3),reason,(unsigned)len,s->hop.context,s->hop.vmwrite);
  if(ok&&leaf==1)d->microcode.loaded=true;
  break;}
 case 16:ok=lpit2_rdtsc(&d->pit,s->native.gpr,rip,(unsigned)(cs&3),reason,(unsigned)len,d->staged_tick,s->hop.context,s->hop.vmwrite)==LPIT_COMMITTED;break;
 case 31:case 32:ok=msr(d,s,reason,rip,(unsigned)len);break;
 case 30:
  if((q>>16)==0x60||(q>>16)==0x64){ok=li8042_read(s->native.gpr,rip,0,reason,q,(unsigned)len,s->hop.context,s->hop.vmwrite);break;}
  if((q>>16)==0x80){ok=lp80_io(&d->post,s->native.gpr,rip,0,reason,q,(unsigned)len,s->hop.context,s->hop.vmwrite);break;}
  if((q>>16)==0x70||(q>>16)==0x71){ok=lrtc_io(&d->rtc,s->native.gpr,rip,0,reason,q,(unsigned)len,d->staged_tick,s->hop.context,s->hop.vmwrite);break;}
  if((q>>16)==0x20||(q>>16)==0x21||(q>>16)==0xa0||(q>>16)==0xa1){
   uint64_t flags;if(d->config.legacy_pic04_enabled){ok=rd(s,0x6820,&flags)&&lpd_ports(&domain,s->native.gpr,rip,q,(unsigned)len,flags,s,sw);break;}if(d->config.legacy_pic_enabled){ok=rd(s,0x6820,&flags)&&pcp_io(&ports,s->native.gpr,rip,0,reason,q,(unsigned)len,flags,s,sw);break;}
   ok=rd(s,0x6820,&flags)&&lpic_io_flags(&d->pic,s->native.gpr,rip,0,reason,q,(unsigned)len,flags,s->hop.context,s->hop.vmwrite);break;
  }
  if(d->config.legacy_pic04_enabled&&((q>>16)==0x40||((q>>16)==0x43&&!(q&8)&&((uint8_t)s->native.gpr[0]>>6)==0))){
   ok=lpd_pit_io(&domain,s->native.gpr,rip,q,(unsigned)len,d->staged_tick,s,sw);break;
  }
  if(d->config.legacy_pic_enabled&&((q>>16)==0x40||((q>>16)==0x43&&!(q&8)&&((uint8_t)s->native.gpr[0]>>6)==0))){
   ok=pt0_io(&staged,s->native.gpr,rip,0,(uint32_t)reason,q,(unsigned)len,d->staged_tick,s,sw);break;
  }
  if((q>>16)==0x61||(q>>16)==0x42||(q>>16)==0x43){
   ok=lpit2_io(&d->pit,s->native.gpr,rip,0,reason,q,(unsigned)len,d->staged_tick,s->hop.context,s->hop.vmwrite)==LPIT_COMMITTED;break;
  }
  if(d->config.legacy_pic04_enabled){ok=lpd_uart_io(&domain,s->native.gpr,rip,q,(unsigned)len,s->hop.context,s->hop.vmwrite);break;}
  ok=lurt_guest_io(&d->uart,s->native.gpr,rip,0,reason,q,(unsigned)len,s->hop.context,s->hop.vmwrite)>=0;break;
 default:break;
 }
done:
 if(ok)d->diagnostic_stage=LGD_STAGE_COMPLETE;
 if(ok&&d->clock_staged){
  if(d->config.legacy_pic04_enabled){d->pic04=domain;lpd_bind(&d->pic04);d->pic04_idle_reason=idle_reason;}
  if(d->config.legacy_pic_enabled){d->legacy.timer=staged;d->ports=ports;d->ports.master=&d->legacy.timer.pic;}
  d->ticks=d->staged_tick;
#ifdef MG_HOST_CLOCK
  if(d->config.host_clock)d->host_clock=host_clock_staged;
#endif
 }
 d->clock_staged=false;d->idle_staged=false;
 if(!ok){d->failed=true;d->activation.failed=true;}
 d->busy=false;return ok;
}
bool lgd_reset(void*p){
 struct lgd_context*d=p;if(!d||!d->configured||d->busy||d->entry_inflight||(d->session&&(d->session->prepared||d->session->enabled||d->session->host.cpu.active||d->session->memory.prepared)))return false;
 if(d->config.apic.transactions&&(!lad_valid(&d->config.apic)||d->config.apic.irq->reserved||d->config.apic.irq->quarantined||d->config.apic.irq->receipt_pending||d->config.apic.transactions->pending))return false;
 if(d->config.irq_adapter&&(d->config.irq_adapter->reserved||d->config.irq_adapter->quarantined))return false;
 if(d->generation==UINT64_MAX)return false;
 struct linux_uart_runtime uart;
 if(!d->config.legacy_pic04_enabled&&!lurt_init(&uart,d->config.irq_ctx,d->config.sync_irq))return false;
 if(d->config.legacy_pic04_enabled)uart=(struct linux_uart_runtime){0};
 d->diagnostic_stage=LGD_STAGE_NONE;d->generation++;d->pic04=(struct lpd_domain){0};d->pic04_run=(struct lpr_runtime){0};d->pic04_idle_reason=0;
 if(d->config.legacy_pic04_enabled&&!lpd_init(&d->pic04,d->generation))return false;
 d->legacy_initialized=false;d->legacy=(struct lir){0};d->ports=(struct pcp){0};
 d->bp=(struct lbp_state){0};d->msr_gp=(struct lgp_state){0};d->post=(struct lp80_state){0};lrtc_init(&d->rtc);lpic_init(&d->pic);d->debug_disabled=(struct ldd_state){0};d->ticks=d->staged_tick=0;d->clock_staged=false;d->idle_staged=false;(void)lpit2_init(&d->pit,0);d->uart=uart;d->pf=(struct lpfg_state){0};d->demand_pf=(struct lnp_state){0};d->high=LHP_UNUSED;d->microcode=(struct lmc_state){0};d->session=NULL;
 #ifdef MG_HOST_CLOCK
 if(d->config.host_clock&&!lhcr_init(&d->host_clock,d->config.host_clock))return false;
 d->clock_irq0_count=d->clock_irq0_last=d->clock_irq0_min=d->clock_irq0_max=0;
#endif
 d->activation=(struct lpa_state){0};d->irq=(struct lig_state){0};d->entry_inflight=false;d->exits=0;d->failed=false;d->ready=true;return true;
}
int lgd_send(void*p,uint8_t byte){
 struct lgd_context*d=p;if(!d||!d->ready||d->failed||d->busy||d->entry_inflight||(d->config.apic.transactions&&!d->activation.active))return -16;
 #ifdef MG_HOST_CLOCK
 if(d->config.host_clock){
  if(d->pic04.master.reserved.serial)return -16; /* byte not accepted; retry after STEP receipt */
  if(!clock_sync(d,false))return -(int)SYLE_GUEST_EBACKEND;
 }
#endif
 if(d->config.legacy_pic04_enabled){d->busy=true;bool accepted=false;bool ok=lpd_send(&d->pic04,byte,&accepted);d->busy=false;if(!ok)d->failed=true;return ok&&accepted?0:-16;}
 d->busy=true;bool accepted=false;enum lurt_result r=lurt_receive(&d->uart,byte,&accepted);d->busy=false;
 return r>=0&&accepted?0:-16;
}
int lgd_space(void*p){
 const struct lgd_context*d=p;
 if(!d||!d->configured||!d->ready||d->failed)return -(int)SYLE_GUEST_ESTATE;
 if(d->busy||d->entry_inflight)return -(int)SYLE_GUEST_EBUSY;
 if(!d->config.legacy_pic04_enabled)return -(int)SYLE_GUEST_ENOTSUP;
 if(!lpd_valid(&d->pic04))return -(int)SYLE_GUEST_EBACKEND;
 if(d->pic04.master.reserved.serial)return -(int)SYLE_GUEST_EBUSY;
 const struct linux_uart*u=&d->pic04.uart.uart;
 if(u->mcr&16)return 0; /* External RX is disconnected during guest loopback. */
 unsigned cap=(u->fcr&1)?LUART_CAPACITY:1u;
 if(u->rc>cap)return -(int)SYLE_GUEST_EBACKEND;
 return (int)(cap-u->rc);
}
int lgd_recv(void*p){
 struct lgd_context*d=p;if(!d||!d->ready||d->failed||d->busy||d->entry_inflight||(d->config.apic.transactions&&!d->activation.active))return -16;
 if(d->config.legacy_pic04_enabled){d->busy=true;bool available=false;uint8_t byte=0;bool ok=lpd_recv(&d->pic04,&available,&byte);d->busy=false;if(!ok)d->failed=true;return ok&&available?byte:-16;}
 d->busy=true;bool available=false;uint8_t byte=0;enum lurt_result r=lurt_pop_tx(&d->uart,&available,&byte);d->busy=false;
 return r>=0&&available?byte:-16;
}
bool lgd_init(struct lgd_context*d,const struct lgd_config*c,struct lgm_service_ops*out){
 if(!d||!c||!out||d->configured||d->ready||d->busy||(!c->legacy_pic04_enabled&&!c->sync_irq)||!c->max_exits||c->max_exits>(1u<<20)||
    !lcpu_host_valid(c->max_basic,c->vendor_b,c->vendor_c,c->vendor_d,c->max_extended,&c->cpu))return false;
 #ifndef MG_HOST_CLOCK
 if(c->host_clock)return false;
#else
 if(c->host_clock&&(!c->legacy_pic04_enabled||c->legacy_idle_advance||!c->host_clock->sample))return false;
#endif
 struct lvp_cpuid_result cp;
 bool guest_apic=c->apic.transactions!=NULL;
 if(c->legacy_idle_advance&&!(c->legacy_pic_enabled||c->legacy_pic04_enabled))return false;
 if(c->legacy_pic04_enabled&&(c->legacy_pic_enabled||guest_apic||c->irq_adapter||c->irq_delivery_enabled||c->irq_platform_ready||c->apic.irq||c->apic.now||c->sync_irq||c->irq_ctx))return false;
 if(c->legacy_pic_enabled&&(guest_apic||c->irq_adapter||c->irq_delivery_enabled||c->irq_platform_ready||c->apic.irq||c->apic.now))return false;
 if(guest_apic&&(c->apic.now!=lgd_apic_now||c->apic.clock_ctx!=d||!lad_valid(&c->apic)||c->irq_adapter||!c->irq_delivery_enabled||!c->irq_platform_ready||
    c->sync_irq!=gia_irq4||c->irq_ctx!=c->apic.irq))return false;
 if(!guest_apic&&(c->apic.irq||c->apic.now))return false;
 if(c->irq_delivery_enabled&&!guest_apic&&((!c->irq_adapter||!c->irq_adapter->enabled)||!c->irq_platform_ready||
    !lvp_cpuid(&c->cpu,1,0,&cp)||!(cp.d&(1u<<9))||!(cp.c&(1u<<21))))return false;
 *d=(struct lgd_context){.config=*c,.configured=true};
 if(!lgd_reset(d))return false;
 *out=(struct lgm_service_ops){.ctx=d,.reset=lgd_reset,.dispatch=lgd_dispatch,.send=lgd_send,.recv=lgd_recv,.space=lgd_space,.before_entry=lgd_before_entry,.after_entry=lgd_after_entry};
#ifdef MG_HOST_CLOCK
 if(c->host_clock){out->clock_start=lgd_clock_start;out->clock_stop=lgd_clock_stop;}
#endif
 return true;
}

/* Authorize an actual owned PF before any IRQ/window side effect. */
static bool owned_event(const struct lgd_context*d,uint64_t event,uint64_t error,uint64_t len,uint64_t vector){
 unsigned owners=(unsigned)d->pf.pending+(unsigned)d->demand_pf.pending+(unsigned)(d->high==LHP_PENDING)+(unsigned)d->msr_gp.pending+(unsigned)d->bp.pending;
 if(vector||owners>1)return false;
 if(!owners)return !event&&!error&&!len;
 if(d->bp.pending)return !d->bp.failed&&d->bp.count>=1&&d->bp.count<=LBP_MAX_FAULTS&&event==UINT64_C(0x80000603)&&!error&&len==1;
 if(d->msr_gp.pending)return !d->msr_gp.failed&&d->msr_gp.count>=1&&d->msr_gp.count<=LGP_MAX_FAULTS&&event==UINT64_C(0x80000b0d)&&!error&&!len;
 if(event!=UINT64_C(0x80000b0e)||len)return false;
 if(d->pf.pending)return !d->pf.closed&&d->pf.count>=1&&d->pf.count<=4&&d->pf.seen==((1u<<d->pf.count)-1)&&error==2;
 if(!d->pf.closed||d->pf.count!=4||d->pf.seen!=15)return false;
 if(d->high==LHP_PENDING)return error==0;
 return d->high==LHP_CONSUMED&&!d->demand_pf.failed&&d->demand_pf.count>=1&&d->demand_pf.count<=LNP_MAX_FAULTS&&
 (error==0||error==2||error==4||error==6||(error==0x14&&d->demand_pf.history[d->demand_pf.count-1].rip==d->demand_pf.history[d->demand_pf.count-1].address))&&error==d->demand_pf.history[d->demand_pf.count-1].error;
}
bool lgd_before_entry(void*p,struct lgs_session*s){
 struct lgd_context*d=p;
 if(!d||!d->configured||!d->ready||d->failed||d->busy||d->entry_inflight)return false;
 d->busy=true;bool ok=false;
 if(!s||!s->prepared||s->failed||!s->state.ready||s->state.host_dirty||!s->state.guest_valid||
    (d->session&&d->session!=s)||d->exits>=d->config.max_exits)goto done;
 d->session=s;
 uint64_t pic_flags;
 if(!s->platform.read_field||!rd(s,0x6820,&pic_flags))goto done;
 if(d->config.legacy_pic04_enabled){
  if(!s->hop.vmwrite)goto done;
  if(!d->pic04_run.ready){if(d->exits||s->native.resume||!lpr_init(&d->pic04_run,&d->pic04.master,s->host.caps.primary))goto done;}
  #ifdef MG_HOST_CLOCK
  if(d->config.host_clock&&!clock_sync(d,false))goto done;
#endif
  if(!lpd_sync(&d->pic04)||!lpd_entry_ok(&d->pic04,pic_flags))goto done;
 }else if(d->config.legacy_pic_enabled){
  if(!s->hop.vmwrite)goto done;
  if(!d->legacy_initialized){
   if(d->exits||s->native.resume||!lir_init(&d->legacy,d->generation,s->host.caps.primary)||!pcp_init(&d->ports,&d->legacy.timer.pic))goto done;
   d->legacy_initialized=true;
  }
  if(!pcp_entry_ok(&d->ports,pic_flags))goto done;
 }else if(!lpic_entry_ok(&d->pic,pic_flags))goto done;
 if(d->config.apic.transactions&&!lpa_before(&d->activation,&d->config.apic,s,&d->config.cpu))goto done;
 if(d->config.irq_delivery_enabled||d->config.legacy_pic_enabled||d->config.legacy_pic04_enabled||d->msr_gp.pending||d->bp.pending||d->demand_pf.pending){
  struct lei_snapshot g={.pf_pending=d->pf.pending||d->demand_pf.pending||d->msr_gp.pending||d->bp.pending,.high_pending=d->high==LHP_PENDING};
  uint64_t b,a,e,v,err,len;
  if(!s->platform.read_field||!s->hop.vmwrite||
     !rd(s,0x6820,&g.rflags)||!rd(s,0x4824,&b)||b>UINT32_MAX||
     !rd(s,0x4826,&a)||a>UINT32_MAX||!rd(s,0x4016,&e)||e>UINT32_MAX||
     !rd(s,0x4408,&v)||v>UINT32_MAX||!rd(s,0x4018,&err)||!rd(s,0x401a,&len))goto done;
  g.blocking=b;g.activity=a;g.entry_info=e;g.vectoring=v;
  if(!owned_event(d,e,err,len,v)||(d->msr_gp.pending&&!(g.rflags&UINT64_C(0x10000))))goto done;
  if(d->config.legacy_pic04_enabled){
   if(!lpr_before(&d->pic04_run,&d->pic04.master,&g,s,sr,sw))goto done;
  }else if(d->config.legacy_pic_enabled){
   if(!lir_before(&d->legacy,&g,s,sr,sw))goto done;
  }else if(d->config.apic.transactions){
   uint64_t now;
   if(d->config.apic.transactions->pending&&lams_retry(d->config.apic.transactions)!=LAMS_COMMITTED)goto done;
   if(!d->config.apic.now(d->config.apic.clock_ctx,&now)||!gia_poll(d->config.apic.irq,now)||
      !lgig_before(&d->irq,d->config.apic.irq,&g,s->hop.context,s->hop.vmwrite))goto done;
  }else if(d->config.irq_delivery_enabled&&!lig_before(&d->irq,d->config.irq_adapter,&g,s->hop.context,s->hop.vmwrite))goto done;
 }
 d->entry_inflight=true;ok=true;
done:if(!ok){d->failed=true;d->activation.failed=true;}d->busy=false;return ok;
}
bool lgd_after_entry(void*p,struct lgs_session*s,const struct lgs_entry_result*r){
 struct lgd_context*d=p;
 if(!d||!d->configured||!d->ready||d->failed||d->busy||!d->entry_inflight)return false;
 d->busy=true;d->entry_inflight=false;bool ok=false;
 if(!s||d->session!=s||!r||s->state.host_dirty)goto done;
 enum lig_outcome outcome=LIG_UNKNOWN;
 /* Proven paths in lvs_run: these return before enter, or enter returned
  * false under the native no-guest-instruction contract. Dirty host is fatal
  * in session and must NEVER reach this callback. */
 if(r->state_result==LVS_BAD_STATE||r->state_result==LVS_CAPTURE_FAILED||r->state_result==LVS_ENTRY_FAILED){
  if(r->fields_valid||r->reason||r->vectoring)goto done;
  outcome=LIG_NO_ENTRY;
 }else if(r->state_result==LVS_EXIT&&r->fields_valid)outcome=LIG_EXIT;
 if(d->config.legacy_pic04_enabled){
  enum pmg_outcome o=outcome==LIG_EXIT?PMG_EXIT:(outcome==LIG_NO_ENTRY?PMG_NO_ENTRY:PMG_UNKNOWN);
  #ifdef MG_HOST_CLOCK_DIAG
  uint64_t previous=d->pic04.master.completed.serial;
#endif
  if(!lpr_after(&d->pic04_run,&d->pic04.master,o,r->reason,r->vectoring,s,sw))goto done;
#ifdef MG_HOST_CLOCK_DIAG
  if(d->config.host_clock&&d->pic04.master.completed.serial!=previous&&d->pic04.master.completed.source==0){
   uint64_t now=d->host_clock.tick;
   if(d->clock_irq0_count){uint64_t gap=now-d->clock_irq0_last;
    if(d->clock_irq0_count==1||gap<d->clock_irq0_min)d->clock_irq0_min=gap;
    if(gap>d->clock_irq0_max)d->clock_irq0_max=gap;
   }
   ++d->clock_irq0_count;d->clock_irq0_last=now;
  }
#endif
 }
 if(d->config.legacy_pic_enabled){
  enum pgg_outcome o=outcome==LIG_EXIT?PGG_EXIT:(outcome==LIG_NO_ENTRY?PGG_NO_ENTRY:PGG_UNKNOWN);
  if(!lir_after(&d->legacy,o,r->reason,r->vectoring,s,sw))goto done;
 }
 if(d->config.irq_delivery_enabled){
  bool reconciled=d->config.apic.transactions?
   lgig_after(&d->irq,d->config.apic.irq,outcome,r->reason,r->vectoring,s->hop.context,s->hop.vmwrite):
   lig_after(&d->irq,d->config.irq_adapter,outcome,r->reason,r->vectoring,s->hop.context,s->hop.vmwrite);
  if(!reconciled)goto done;
 }
 if(outcome==LIG_UNKNOWN)goto done;
 ok=true;
done:if(!ok){d->failed=true;d->activation.failed=true;}d->busy=false;return ok;
}
