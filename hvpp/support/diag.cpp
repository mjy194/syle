#include "diag.hpp"
#include "diag_abi.h"
extern "C" {
#include "compact_trace.h"
}
namespace syle::diag {
namespace {
    constinit syle_diag_sink sink{};
    constinit syle_diag_perf_ops perf_ops{};
    constinit foc_trace trace{};
#ifdef SYLE_DIAG_SMALL_BUFFER
    constinit char trace_bytes[1024u*1024u]{};
#else
    constinit char trace_bytes[2u*1024u*1024u]{};
#endif
#ifdef SYLE_DIAG_CAPTURE
    constinit uint8_t captured[65536]{};
#endif
    constinit unsigned captured_count{};
    constinit bool deferred{},finished{},muted{},capture{},enabled{};
    constinit bool first_cpuid{},first_pause{},first_step{};
    constinit const char *bsp_branch{};
    constinit uint64_t bsp_nested_runs{};
    bool same(const char *a,const char *b){
        if(!a||!b)return a==b;
        while(*a&&*a==*b){++a;++b;}
        return *a==*b;
    }
    void log_text(const char *s){if(sink.text&&s)sink.text(s);}
    void log_hex(uint64_t n){if(sink.hex)sink.hex(n);}
    uint64_t fmp_tsc(){return perf_ops.tsc?perf_ops.tsc():0;}
    bool rd(uint32_t f,uint64_t *v){return perf_ops.read&&perf_ops.read(f,v);}
    uint64_t krnl_log_base(){return perf_ops.log_base();}
    const char *krnl_log_buffer(size_t *n){return perf_ops.log_buffer(n);}
    bool observation_sink(void *,const char *bytes,size_t count){
        char chunk[129];
        for(size_t off=0;off<count;){
            size_t n=count-off;
            if(n>128)n=128;
            for(size_t i=0;i<n;++i)chunk[i]=bytes[off+i];
            chunk[n]=0;log_text(chunk);off+=n;
        }
        return true; // A synchronous sink call is not an acknowledgement.
    }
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
 perf_number(" gen=",perf_ops.generation?perf_ops.generation():0);
 perf_number(" tsc=",ticks);
}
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

static struct bsp_event make_event(const char *kind,unsigned vector,unsigned source,uint64_t rip,unsigned tpr){
 return {kind,fmp_tsc(),rip,vector,source,tpr};
}
static void perf_remember(struct bsp_event e){
 irq_trace.recent[irq_trace.next]=e;
 irq_trace.next=(irq_trace.next+1)%BSP_HISTORY;
 if(irq_trace.count<BSP_HISTORY)irq_trace.count++;
 if(irq_trace.parked&&irq_trace.after_count<BSP_HISTORY)
  irq_trace.after[irq_trace.after_count++]=e;
}
static void perf_wake(unsigned vector,uint64_t rip,unsigned tpr){
 if(!irq_trace.parked)return;
 irq_trace.wake_origin=irq_trace.origin[vector];
 irq_trace.wake=make_event("wake",vector,0,rip,tpr);
 /* Distinguish D1 already queued at HLT from a later arrival. Record the priority
  * saved at HLT rather than the priority inside the interrupt handler. */
 const struct bsp_event *priority=&irq_trace.at_hlt_priority;
 if(vector==0xd1&&irq_trace.wake_origin.kind&&priority->source>=0xd0&&priority->tpr==0&&irq_trace.hlt.tpr==0){
  unsigned sample=same(priority->kind,"clock_readback")?2u:1u;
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
static void perf_queue(const char *kind,unsigned vector,unsigned source,unsigned tpr){
 struct bsp_event e=make_event(kind,vector,source,0,tpr);
 const struct bsp_event *prev=&irq_trace.origin[vector];
 bool repeated=irq_trace.parked&&prev->tsc>=irq_trace.hlt.tsc&&
               prev->kind==kind&&prev->source==source&&prev->tpr==e.tpr;
 irq_trace.origin[vector]=e;
 if(!repeated)perf_remember(e);
}
static void perf_priority(const char *kind,unsigned before,unsigned after,uint64_t rip){
 if(before==after)return;
 if(!rip&&!rd(0x681e,&rip))rip=0;
 struct bsp_event e=make_event(kind,0,before,rip,after);
 e.tpr=after;
 if(irq_trace.reported&&irq_trace.wake.kind&&!irq_trace.priority_after_wake.kind)
  irq_trace.priority_after_wake=e;
 irq_trace.priority=e;
 perf_remember(e);
}
static void perf_hlt(uint64_t rip,uint64_t flags,unsigned tpr){
 if(irq_trace.reported)return;
 irq_trace.hlt=make_event("hlt",0,static_cast<unsigned>(flags),rip,tpr);
 irq_trace.at_hlt_priority=irq_trace.priority;
 irq_trace.before_count=irq_trace.count;
 for(unsigned i=0;i<irq_trace.count;i++)
  irq_trace.before[i]=irq_trace.recent[(irq_trace.next+BSP_HISTORY-irq_trace.count+i)%BSP_HISTORY];
 irq_trace.after_count=0;
 irq_trace.wake={};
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
static bool perf_bsp_watch(const syle_diag_poll_view &v,syle_diag_watch_snapshot snapshot){
 if(bsp_watch.record[0]){
  if(krnl_log_base()<=bsp_watch.log_position)return irq_trace.reported&&perf_irq_followup();
  size_t len;
  krnl_log_buffer(&len);
  bsp_watch.log_position=krnl_log_base()+len;
  log_text(bsp_watch.record);
  return true;
 }
 if(!bsp_watch.since||v.exits!=bsp_watch.exits||bsp_nested_runs!=bsp_watch.nested_runs){
  bsp_watch.exits=v.exits;
  bsp_watch.nested_runs=bsp_nested_runs;
  bsp_watch.since=v.ref;
  return false;
 }
 /* Use host time even when a scheduler branch skips the virtual clock. */
 uint64_t now;
 if(!perf_ops.sample(&now)||now<bsp_watch.since||now-bsp_watch.since<UINT64_C(50000000))return false;
 syle_diag_watch_view w{};
 snapshot(&w);
 size_t len;
 krnl_log_buffer(&len);
 bsp_watch.log_position=krnl_log_base()+len;
 perf_header("BSP_STALL",fmp_tsc());
 perf_number(" idle100ns=",now-bsp_watch.since);
 log_text(" branch=");log_text(bsp_branch);
 perf_number(" exits=",v.exits);perf_number(" last_exit=",v.reason);
 perf_number(" halted=",w.halted);
 if(w.has_parked)perf_number(" parked=",w.parked);
 perf_vmcs_field(" rip=",0x681e);perf_vmcs_field(" rflags=",0x6820);
 perf_vmcs_field(" activity=",0x4826);perf_vmcs_field(" blocking=",0x4824);
 perf_vmcs_field(" entry_event=",0x4016);
 if(w.has_nested){
  perf_number(" nested_halted=",w.nested_halted);perf_number(" nested_if=",w.nested_if);
  uint64_t rip;
  if(perf_ops.nested_rip&&perf_ops.nested_rip(&rip))perf_number(" l2_rip=",rip);
  else log_text(" l2_rip=unavailable");
 }
 perf_number(" lapic_eligible=",w.eligible);perf_number(" vector=",w.vector);
 perf_number(" nmi=",w.nmi);perf_number(" tpr=",w.tpr);perf_number(" ppr=",w.ppr);perf_number(" svr=",w.svr);
 for(unsigned i=0;i<8;i++)perf_number(i?",":" irr_lo_to_hi=",w.irr[i]);
 for(unsigned i=0;i<8;i++)perf_number(i?",":" isr_lo_to_hi=",w.isr[i]);
 perf_number(" timer_armed=",w.timer_armed);perf_number(" timer_lvt=",w.timer_lvt);
 perf_number(" pic_irr=",w.pic_irr);perf_number(" pic_imr=",w.pic_imr);
 perf_number(" pic_window=",w.pic_window);
 log_text("\n");
 if(irq_trace.hlt.kind&&irq_trace.parked){
  irq_trace.reported=true;
  if(perf_ops.trace_stall)perf_ops.trace_stall(irq_trace.hlt.rip);
  perf_print_event("last_priority",&irq_trace.at_hlt_priority);
  for(unsigned i=0;i<irq_trace.before_count;i++)perf_print_event("before",&irq_trace.before[i]);
  perf_print_event("halt",&irq_trace.hlt);
  /* Fetch once, while the BSP still owns the halted address space. */
  if(perf_ops.fetch&&irq_trace.hlt.rip>=14){
   uint8_t bytes[15];
   unsigned count=perf_ops.fetch(irq_trace.hlt.rip-14,bytes);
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
   if(w.irr[v/32]&(UINT32_C(1)<<(v%32)))perf_print_event("pending",&irq_trace.origin[v]);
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
static uint64_t display_system_root,display_pdo;

static bool display_read(uint64_t root,uint64_t va,void *dst,unsigned size){
 if(va<UINT64_C(0xffff800000000000)||va>UINT64_MAX-size)return false;
 return perf_ops.display_read(root,va,dst,size);
}
static bool display_image(uint64_t root,uint64_t base,uint32_t stamp,uint32_t size){
 uint16_t mz;uint32_t off,signature,time,image_size;
 return display_read(root,base,&mz,2)&&mz==0x5a4d&&
        display_read(root,base+0x3c,&off,4)&&off<4096&&
        display_read(root,base+off,&signature,4)&&signature==0x4550&&
        display_read(root,base+off+8,&time,4)&&time==stamp&&
        display_read(root,base+off+0x50,&image_size,4)&&image_size==size;
}
/* Find the FDO attached to a started BasicDisplay PDO. DriverStart and the
 * miniport context's PDO back-pointer validate the chain at each sample. */
static uint64_t display_adapter(uint64_t root,uint64_t pdo){
 uint64_t dev,driver,image,ext,ctx,owner;
 if(!display_read(root,pdo+0x18,&dev,8))return 0;
 for(unsigned i=0;dev&&i<8;i++){
  if(display_read(root,dev+8,&driver,8)&&display_read(root,driver+0x18,&image,8)&&
     display_image(root,image,0x9c875403,0x1a000)&&display_read(root,dev+0x40,&ext,8)&&
     display_read(root,ext+0x30,&ctx,8)&&display_read(root,ctx,&owner,8)&&owner==pdo)return ctx;
  if(!display_read(root,dev+0x18,&dev,8))break;
 }
 return 0;
}
static uint64_t display_find_adapter(uint64_t root,uint64_t nt){
 uint64_t ctx=display_pdo?display_adapter(root,display_pdo):0;
 if(ctx)return ctx;
 uint64_t node,stack[32];unsigned depth=0;
 if(!display_read(root,nt+0xf8b400,&node,8))return 0; /* IopRootDeviceNode */
 for(unsigned seen=0;node&&seen<256;seen++){
  uint64_t pdo,child,sibling;
  if(display_read(root,node+32,&pdo,8)&&(ctx=display_adapter(root,pdo))){
   display_pdo=pdo;return ctx;
  }
  if(!display_read(root,node,&sibling,8)||!display_read(root,node+8,&child,8))break;
  if(child&&sibling){if(depth==32)break;stack[depth++]=sibling;}
  node=child?child:sibling?sibling:depth?stack[--depth]:0;
 }
 return 0;
}
static void perf_windows_display(uint64_t lstar){
 uint64_t nt=lstar-0xbb3200; /* Version-pinned KiSystemCall64Shadow. */
 uint64_t root=display_system_root;
 if(!display_image(root,nt,0x9ab641ba,0x1450000)){
  if(!rd(0x6802,&root)||!display_image(root,nt,0x9ab641ba,0x1450000)){
   log_text(" win_display=kernel_unavailable");return;
  }
  uint64_t system,other_root;
  if(display_read(root,nt+0xfc5ab0,&system,8)&&display_read(root,system+40,&other_root,8))
   display_system_root=other_root;
 }
 uint64_t boot;
 if(display_read(root,nt+0xeeff30,&boot,8))perf_number(" win_boot_gpa=",boot);
 uint64_t ctx=display_find_adapter(root,nt),mapped,physical,gpa;uint32_t flags;
 if(!ctx||!display_read(root,ctx+0x300,&physical,8)||!display_read(root,ctx+0x314,&flags,4)||
    !display_read(root,ctx+0x328,&mapped,8)){log_text(" win_display=adapter_unavailable");return;}
 perf_number(" win_mode_gpa=",physical);perf_number(" win_blit_va=",mapped);
 perf_number(" win_mode_flags=",flags);
 if(!mapped){log_text(" win_display=unmapped");return;}
 if(!perf_ops.display_translate(root,mapped,&gpa)){log_text(" win_display=translation_unavailable");return;}
 perf_number(" win_blit_gpa=",gpa);log_text(" win_display=mapped");
}
/* Emit a five-second history; persist promptly at screen edges, then take
 * one-second samples for ten seconds. Count lit pixels in the guest source
 * image, not the border added by the host or the physical panel output. */
static bool perf_screen(const syle_diag_poll_view &v){
 const auto *d=&v.display;
 const auto ref=v.ref;
 const uint64_t second=10000000;
 if(!screen_trace.polls)screen_trace.start=ref;
 bool long_session=ref-screen_trace.start>1800*second;
 if(screen_trace.polls&&ref-screen_trace.last_poll>screen_trace.max_gap)
  screen_trace.max_gap=ref-screen_trace.last_poll;
 screen_trace.polls++;
 screen_trace.last_poll=ref;
 bool black=d->frames&&d->lit<=d->pixels/1000;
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
 perf_number(" frames=",d->frames);perf_number(" lit=",d->lit);perf_number(" pixels=",d->pixels);
 perf_number(" ramfb_gpa=",v.ramfb_gpa);
 perf_number(" ramfb_gen=",v.ramfb_generation);
 perf_number(" sampled_gpa=",d->source_gpa);
 perf_number(" sampled_gen=",d->source_generation);
 perf_number(" rgb_hash=",d->hash);
 if(v.trace_display&&perf_ops.display_read&&perf_ops.display_translate)perf_windows_display(v.lstar);
 perf_number(" exits=",v.exits);
 perf_number(" key_ready=",v.key_ready);perf_number(" key_reads=",v.key_reads);
 perf_number(" last_key_ref=",v.last_key_ref);
 perf_number(" read_ticks=",v.read_ticks);perf_number(" write_ticks=",v.write_ticks);
 perf_number(" flush_ticks=",v.flush_ticks);
 uint64_t host_writes;
 if(perf_ops.usb_writes&&perf_ops.usb_writes(&host_writes))perf_number(" usb_writes=",host_writes);
 log_text("\n");
 if(perf_ops.usb_report)perf_ops.usb_report();
 screen_trace.max_gap=0;
 /* Limit USB log writes on rapidly flickering or recovering screens. */
 return !screen_trace.last_dump || ref-screen_trace.last_dump>=30*second ||
        ((edge||post)&&ref-screen_trace.last_dump>=2*second);
}
}
void bind(syle_diag_sink s,bool c) noexcept {sink=s;capture=c;}
void set_perf(syle_diag_perf_ops o,bool active) noexcept {perf_ops=o;enabled=active;}
void reset() noexcept {
    trace={};deferred=finished=muted=false;captured_count=0;
    first_cpuid=first_pause=first_step=false;
}
bool start() noexcept {return foc_init(&trace,trace_bytes,sizeof trace_bytes,nullptr,observation_sink);}
bool defer() noexcept {if(!foc_defer(&trace))return false;deferred=true;return true;}
bool ok() noexcept {return trace.ready&&!trace.failed&&!finished;}
void quiet(bool b) noexcept {muted=b;}
bool quiet() noexcept {return muted;}
void direct() noexcept {muted=deferred=false;}
void retire() noexcept {direct();finished=true;}
void text(const char *s) noexcept {
    if(muted)return;
    if(deferred){size_t n=0;while(s[n])++n;(void)foc_text(&trace,s,n);}else log_text(s);
}
void hex(uint64_t n) noexcept {
    if(muted)return;
    if(deferred)(void)foc_hex(&trace,n);else log_hex(n);
}
void finish() noexcept {
    if(sink.drain_mode)sink.drain_mode();
    if(finished)return;
    finished=true;deferred=false;
    log_text("OVMF.TRACE guest_execution_stopped_deferred_dump_begin\n");
    (void)foc_flush(&trace);
    log_text("OVMF.TRACE dump_end failed=");log_hex(trace.failed);
    log_text(" incomplete=");log_hex(trace.incomplete);
    log_text(" text_calls=");log_hex(trace.text_calls);log_text(" hex_calls=");log_hex(trace.hex_calls);
    log_text(" requested_bytes=");log_hex(trace.requested_bytes);log_text(" accepted_logical_bytes=");log_hex(trace.accepted_bytes);
    log_text(" sink_attempted_bytes=");log_hex(trace.sink_attempted_bytes);log_text(" dropped_bytes=");log_hex(trace.dropped_bytes);
    log_text(" encoded_bytes=");log_hex(trace.encoded_bytes);log_text(" dictionary_entries=");log_hex(trace.dict_count);
    log_text(" decoded_events=");log_hex(trace.decoded_events);log_text(" decoded_bytes=");log_hex(trace.decoded_bytes);
    log_text(" compact_v1_selected_records_only_same30s_sameVMslice_no_new_clock_sample\n");
}
void dump_fail() noexcept {
    if(!sink.text)return;
    deferred=false;log_text("OVMF.TRACE unsafe_host_fatal_no_drain_guarantee\n");
}
syle_diag_receipt receipt() noexcept {return {trace.failed,trace.dropped_bytes,trace.encoded_bytes};}
void console_byte(uint8_t byte,void (*emit)(uint8_t)) noexcept {
#ifdef SYLE_DIAG_CAPTURE
    if(capture){
        if(captured_count==sizeof captured)captured_count=0;
        captured[captured_count++]=byte;
    }
#endif
    if(emit)emit(byte);
}
const uint8_t *console_data() noexcept {
#ifdef SYLE_DIAG_CAPTURE
    return captured;
#else
    return nullptr;
#endif
}
unsigned console_count() noexcept {return captured_count;}
void on_exit(bool &seen,const char *label,uint64_t rip) noexcept {
    if(seen||!sink.text)return;
    seen=true;log_text(label);log_hex(rip);log_text("\n");
}
void on_exit(syle_diag_first kind,uint64_t rip) noexcept {
    switch(kind){
    case SYLE_DIAG_FIRST_CPUID:on_exit(first_cpuid,"WIN.USER_CPUID retired_rip=",rip);break;
    case SYLE_DIAG_FIRST_PAUSE:on_exit(first_pause,"WIN.USER_PAUSE retired_rip=",rip);break;
    case SYLE_DIAG_FIRST_STEP:on_exit(first_step,"WIN.DR6 guest_read_BS_rip=",rip);break;
    }
}
void on_stage(const char *stage) noexcept {
    if(!enabled)return;
    perf_header("BOOT",fmp_tsc());log_text(" stage=");log_text(stage);log_text("\n");
}
void on_irq(syle_diag_irq_kind kind,const char *label,unsigned vector,unsigned source,uint64_t rip,unsigned tpr) noexcept {
    if(!enabled||vector>=256)return;
    switch(kind){
    case SYLE_DIAG_IRQ_EVENT:perf_remember(make_event(label,vector,source,rip,tpr));break;
    case SYLE_DIAG_IRQ_QUEUE:perf_queue(label,vector,source,tpr);break;
    case SYLE_DIAG_IRQ_PRIORITY:perf_priority(label,source,tpr,rip);break;
    case SYLE_DIAG_IRQ_HALT:perf_hlt(rip,source,tpr);break;
    case SYLE_DIAG_IRQ_WAKE:perf_wake(vector,rip,tpr);break;
    }
}
bool on_disp(const syle_diag_poll_view &v) noexcept {return enabled&&perf_screen(v);}
void set_branch(const char *s) noexcept {if(enabled)bsp_branch=s;}
void nested_run() noexcept {if(enabled)++bsp_nested_runs;}
void begin_perf() noexcept {
    if(!enabled)return;
    display_system_root=display_pdo=0;
    bsp_watch={};irq_trace={};screen_trace={};
    bsp_branch="start";bsp_nested_runs=0;
    perf_checkpoint=0;
    perf_irq_seen=perf_frame_seen=perf_user_seen=false;
}
bool poll(const syle_diag_poll_view &v,syle_diag_watch_snapshot snapshot) noexcept {
    if(!enabled)return false;
    static constexpr unsigned seconds[]={0,1,5,15,30,60,120,300,600,1200};
    if(!perf_irq_seen&&v.irq_active){perf_irq_seen=true;on_stage("firmware_vm.interrupts");}
    if(!perf_frame_seen&&v.display.frames){perf_frame_seen=true;on_stage("first_scanout");}
    if(!perf_user_seen&&(first_cpuid||first_pause)){perf_user_seen=true;on_stage("user_mode_exit");}
    bool dump=on_disp(v);
    if(snapshot&&perf_ops.log_base&&perf_ops.log_buffer&&perf_ops.sample&&perf_bsp_watch(v,snapshot))dump=true;
    if(v.checkpoint_failed)screen_trace.last_dump=0;
    if(!perf_checkpoint)perf_ref_origin=v.ref;
    if(perf_checkpoint<sizeof seconds/sizeof seconds[0]&&
       v.ref-perf_ref_origin>=static_cast<uint64_t>(seconds[perf_checkpoint])*10000000){
        ++perf_checkpoint;
        uint64_t ref=v.ref,sample;
        if(perf_ops.sample&&perf_ops.sample(&sample))ref=sample;
        const auto ticks=fmp_tsc();
        const auto waited=perf_ops.wait_ticks?perf_ops.wait_ticks():0;
        perf_header("SAMPLE",ticks);
        perf_number(" ref100ns=",ref);perf_number(" vcpus=",v.vcpus);perf_number(" bsp_exits=",v.exits);
        if(v.e1_enabled){
            perf_vmcs_field(" bsp_ip=",0x681e);
            perf_number(" e1_sequence=",v.e1_sequence);perf_number(" e1_active=",v.e1_active);
        }
        perf_number(" bsp_guest_ticks=",v.bsp_guest_ticks);
        perf_number(" ap_wait_ticks=",waited);
        perf_number(" reads=",v.disk_reads);perf_number(" writes=",v.disk_writes);
        perf_number(" writeback=",v.disk_writeback);perf_number(" flushes=",v.disk_flushes);
        perf_number(" disk_ticks=",v.disk_ticks);perf_number(" max_notify_ticks=",v.max_notify_ticks);
        perf_number(" frames=",v.display.frames);perf_number(" draw_ticks=",v.display.present_ticks);
        log_text("\n");dump=true;
    }
    if(dump)screen_trace.last_dump=v.ref;
    return dump;
}
} // namespace syle::diag

extern "C" {
void syle_diag_bind(syle_diag_sink s,bool b){syle::diag::bind(s,b);}
void syle_diag_set_perf(syle_diag_perf_ops o,bool b){syle::diag::set_perf(o,b);}
void syle_diag_reset(){syle::diag::reset();}
bool syle_diag_start(){return syle::diag::start();}
bool syle_diag_defer(){return syle::diag::defer();}
bool syle_diag_ok(){return syle::diag::ok();}
void syle_diag_finish(){syle::diag::finish();}
void syle_diag_dump_fail(){syle::diag::dump_fail();}
void syle_diag_direct(){syle::diag::direct();}
void syle_diag_retire(){syle::diag::retire();}
void syle_diag_set_quiet(bool b){syle::diag::quiet(b);}
bool syle_diag_quiet(){return syle::diag::quiet();}
void syle_diag_text(const char *s){syle::diag::text(s);}
void syle_diag_hex(uint64_t v){syle::diag::hex(v);}
syle_diag_receipt syle_diag_receipt_get(){return syle::diag::receipt();}
void syle_diag_console(uint8_t b,void (*emit)(uint8_t)){syle::diag::console_byte(b,emit);}
const uint8_t *syle_diag_console_data(){return syle::diag::console_data();}
unsigned syle_diag_console_count(){return syle::diag::console_count();}
void syle_diag_first_exit(bool *s,const char *tag,uint64_t rip){syle::diag::on_exit(*s,tag,rip);}
void syle_diag_bsp_first(syle_diag_first kind,uint64_t rip){syle::diag::on_exit(kind,rip);}
void syle_diag_stage(const char *stage){syle::diag::on_stage(stage);}
void syle_diag_irq(syle_diag_irq_kind k,const char *s,unsigned v,unsigned d,uint64_t r,unsigned t){syle::diag::on_irq(k,s,v,d,r,t);}
void syle_diag_branch(const char *s){syle::diag::set_branch(s);}
void syle_diag_nested_run(){syle::diag::nested_run();}
void syle_diag_perf_begin(){syle::diag::begin_perf();}
bool syle_diag_poll(const syle_diag_poll_view *v,syle_diag_watch_snapshot snapshot){return syle::diag::poll(*v,snapshot);}
}
