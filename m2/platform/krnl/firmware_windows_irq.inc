#include "ioapic.h"
/* The dispatcher serializes MMIO and IRQ changes while the vCPUs are stopped. */
static struct {
 struct ioapic io;
 struct guest_apic lapic;
 uint64_t staged,accepted,eois;
 bool active,native_pause,native_paging;
 uint64_t shadow_page;
 volatile uint8_t *shadow;
 uint8_t threshold;
 uint8_t id,destination[IOAPIC_PINS];
 uint16_t delivery[IOAPIC_PINS];
} windows_irq;
#ifdef SYLE_M2_HOST_PARALLEL
static _Alignas(4096) uint8_t win_msr_bitmap[4096];
static bool win_bitmap_ready;
#endif
static bool win_irq_active(void){return windows_irq.active;}
/* VMX updates the priority byte on MOV CR8. MMIO accesses still exit
 * and use the same value. Interrupt selection and EOI stay in software. */
static uint64_t win_shadow_controls(uint64_t primary){
 return (primary&~(UINT64_C(3)<<19))|(UINT64_C(1)<<21);
}
/* Run guest paging operations locally when the VMX controls permit. */
static uint64_t win_paging_primary(uint64_t primary){
 uint64_t native=(1u<<9)|(1u<<16);
#ifdef SYLE_M2_HOST_PARALLEL
 /* EPT bounds every hardware page walk. In long mode with PCID masked,
  * import and admit the actual aligned guest root before exit emulation. */
 native|=1u<<15;
#endif
 return primary&~((~host.caps.primary)&native);
}
static bool win_enable_paging(bool *enabled){
 if(*enabled||(host.caps.cr4_fixed0&0x80)||!(host.caps.cr4_fixed1&0x80))return true;
 uint64_t mask,primary;
 if(!rd(0x6002,&mask)||mask!=UINT64_MAX||!rd(0x4002,&primary))return false;
 if(!irq_write(0,0x6002,mask&~UINT64_C(0x80))||
    !irq_write(0,0x4002,win_paging_primary(primary)))return false;
 *enabled=true;
 return true;
}
/* Import PGE without exposing VMXE. Admit the current page-table root
 * before any host software uses it to walk guest memory. */
static bool win_sync_paging(struct fcm_state *current){
 uint64_t hardware;
 if(!rd(0x6804,&hardware))return false;
#ifdef SYLE_M2_HOST_PARALLEL
 uint64_t root;
 if(!rd(0x6802,&root)||(root&4095)||!fwm_ram_range(root,4096))return false;
 current->cr3=root;
#endif
 current->cr4=(current->cr4&~UINT64_C(0x80))|(hardware&0x80);
 return true;
}
static uint64_t win_primary_controls(uint64_t planned){
#ifdef SYLE_M2_HOST_PARALLEL
 if(win_bitmap_ready)planned|=1u<<28;
#endif
 if(windows_irq.native_paging)planned=win_paging_primary(planned);
 if(win_bsp_tsc.sequence)planned=(planned&~(UINT64_C(1)<<12))|8;
 if(windows_irq.native_pause)planned&=~(UINT64_C(1)<<30);
 return windows_irq.shadow?win_shadow_controls(planned):planned;
}
/* The verified reference page and VMX use different fractional widths.
 * Use the conversion anchored by m2_hv_ref_sample, including this CPU's
 * guest TSC adjustment. Sequence invalidation restores RDTSC exits. */
static bool win_tsc_update(struct win_tsc_binding *binding,uint64_t adjustment,bool eligible){
 const uint64_t trap=UINT64_C(1)<<12,offset=UINT64_C(1)<<3,scale=UINT64_C(1)<<25;
 uint32_t sequence=0;
 if(eligible&&windows_irq.active&&!(host.caps.primary&trap)&&(host.caps.primary&(offset<<32))&&
    (host.caps.secondary&(scale<<32))&&m2_hv_ref.vmx_multiplier&&
    m2_hv_ref_sequence_valid(m2_hv_ref.verified_sequence))sequence=m2_hv_ref.verified_sequence;
 if(binding->sequence==sequence&&(!sequence||binding->adjustment==adjustment))return true;
 uint64_t primary,secondary;
 if(!rd(0x4002,&primary)||!rd(0x401e,&secondary))return false;
 if(sequence){
  if(!wr(0x2032,m2_hv_ref.vmx_multiplier)||
     !wr(0x2010,m2_hv_ref.vmx_offset-virtual_tsc.origin+adjustment)||
     !wr(0x401e,secondary|scale)||!wr(0x4002,(primary&~trap)|offset))return false;
 }else if(!wr(0x4002,(primary&~offset)|trap)||!wr(0x401e,secondary&~scale))return false;
 *binding=(struct win_tsc_binding){sequence,adjustment};
 return true;
}
static bool win_tpr_bind(uint64_t *pa,volatile uint8_t **shadow,uint8_t priority){
 if((host.caps.primary&(3u<<19))||!(host.caps.primary&(UINT64_C(1)<<53)))return true;
 uint64_t primary;
 if(!rd(0x4002,&primary))return false;
 if(!*pa)*pa=pmm_alloc_page();
 if(!*pa)return false;
 uint8_t *page=paging_phys_to_virt(*pa);
 if(!page)return false;
 for(unsigned i=0;i<4096;i++)page[i]=0;
 page[0x80]=priority;
 if(!irq_write(0,0x2012,*pa)||!irq_write(0,0x401c,0)||
    !irq_write(0,0x4002,win_shadow_controls(primary)))return false;
 *shadow=page+0x80;
 return true;
}
#ifdef SYLE_M2_HOST_PARALLEL
#include "firmware_windows_msr_switch.inc"
static bool win_enable_msr_bitmap(void){
 const uint32_t control=1u<<28;
 if(!(host.caps.primary&((uint64_t)control<<32)))return true;
 uintptr_t page=(uintptr_t)win_msr_bitmap;
 if(!win_bitmap_ready){
  if(paging_phys_to_virt(page)!=win_msr_bitmap||!paging_page_rw_wb(page))return false;
  for(unsigned i=0;i<sizeof win_msr_bitmap;i++)win_msr_bitmap[i]=255;
  /* FS/GS bases are switched by the VMCS, KERNEL_GS_BASE by the MSR
   * lists. All other MSRs continue to use the existing dispatch policy. */
  for(unsigned bit=0x100;bit<=0x102;bit++){
   win_msr_bitmap[1024+bit/8]&=~(1u<<(bit%8));
   win_msr_bitmap[3072+bit/8]&=~(1u<<(bit%8));
  }
 }
 uint64_t primary;
 if(!rd(0x4002,&primary)||!irq_write(0,0x2004,page)||!irq_write(0,0x4002,primary|control))return false;
 win_bitmap_ready=true;
 return true;
}
static bool win_allow_native_pause(void){
 uint64_t primary;
 return rd(0x4002,&primary)&&irq_write(0,0x4002,primary&~(UINT64_C(1)<<30));
}
#endif
static void win_tpr_readback(const char *source){
 (void)source; /* The event label is compiled out without boot telemetry. */
 if(windows_irq.shadow){
  uint8_t tpr=*windows_irq.shadow;
  perf_priority(source,windows_irq.lapic.irq.tpr,tpr,0);
  active_apic.device.apic.irq.tpr=windows_irq.lapic.irq.tpr=tpr;
 }
}
static bool win_tpr_threshold(void){
 /* Parallel vCPUs recheck pending interrupts at bounded preemption exits.
  * The single-vCPU path also arms a hardware TPR threshold. */
 if(!windows_irq.shadow)return true;
#ifdef SYLE_M2_DUAL_VCPU
 return true;
#else
 struct lapic unmasked=windows_irq.lapic.irq;
 unmasked.tpr=0;
 uint8_t vector,threshold=0;
 if(lapic_select(&unmasked,&vector)&&(vector>>4)<=(windows_irq.lapic.irq.tpr>>4))
  threshold=vector>>4;
 if(threshold==windows_irq.threshold)return true;
 if(!irq_write(0,0x401c,threshold))return false;
 windows_irq.threshold=threshold;
 return true;
#endif
}
#ifdef SYLE_M2_DUAL_VCPU
static struct guest_apic *firmware_lapic(unsigned id);
#endif
static bool win_io_enqueue(void *context,uint8_t vector){
 struct ioapic *io=context;
 for(unsigned pin=0;pin<IOAPIC_PINS;pin++){
  uint32_t low=io->pins[pin].low;
  if((low&0x10000)||(uint8_t)low!=vector)continue;
  unsigned destination=windows_irq.destination[pin],delivery=windows_irq.delivery[pin];
  bool level=(low&0x8000)!=0;
#ifdef SYLE_M2_DUAL_VCPU
  struct guest_apic *lowest=0;
  for(unsigned id=0;id<FW_CPU_COUNT;id++){
   struct guest_apic *apic=firmware_lapic(id);
   if(destination!=255&&((delivery&0x800)?!guest_apic_logical_target(apic->dfr,apic->ldr,destination):destination!=id))continue;
   if(delivery&0x100){
    if(!lowest||lapic_ppr(&apic->irq)<lapic_ppr(&lowest->irq))lowest=apic;
   }else{
    if(!guest_apic_enqueue(apic,vector,level))return false;
    if(!id)perf_queue("ioapic_pin",vector,pin);
   }
  }
  if(!lowest)return true;
  if(!guest_apic_enqueue(lowest,vector,level))return false;
  if(lowest==firmware_lapic(0))perf_queue("ioapic_pin",vector,pin);
  return true;
#else
  if(destination!=255&&((delivery&0x800)?!guest_apic_logical_target(windows_irq.lapic.dfr,windows_irq.lapic.ldr,destination):destination!=0))return false;
  return guest_apic_enqueue(&windows_irq.lapic,vector,level);
#endif
 }
 return false;
}
static void win_irq_reset(void){
 windows_irq=(__typeof__(windows_irq)){
#ifdef SYLE_M2_DUAL_VCPU
 .id=FW_CPU_COUNT
#else
 .id=1
#endif
 };
 ioapic_init_guest(&windows_irq.io,win_io_enqueue,&windows_irq.io);
}
static bool win_irq_line(unsigned pin,bool asserted){
 return ioapic_set_irq(&windows_irq.io,pin,asserted);
}
static uint8_t win_ps2_in(uint16_t port){
 uint8_t value;__asm__ volatile("inb %w1,%0":"=a"(value):"Nd"(port));return value;
}
static void win_ps2_out(uint16_t port,uint8_t value){
 /* Real laptop EC-emulated i8042 controllers require waiting for IBE (bit 1 == 0). */
 for(unsigned i=0;i<100000u&&(win_ps2_in(0x64)&2);i++)__asm__ volatile("pause");
 __asm__ volatile("outb %0,%w1"::"a"(value),"Nd"(port));
}
#include "virtio_blk/xhci_bot.h"
#include "firmware_windows_ps2.inc"
static bool win_lapic_time(uint64_t *now){
 uint64_t origin=active_apic.clock.timer.origin;
 if(active_apic.reference<origin||active_apic.reference-origin>UINT64_MAX/(10*LAPIC_TIMER_BASE_TICKS))return false;
 *now=(active_apic.reference-origin)*(10*LAPIC_TIMER_BASE_TICKS);
 return true;
}
static bool win_irq_handoff(void){
 if(windows_irq.active)return true;
 const struct fti_owner *owner=&irq_session.owner;
 if(!irq_session.ready||!owner->masked||owner->pending||owner->in_service||owner->reserved||
    irq_session.active_attempt||irq_window.armed||disk_pic_run.inflight||disk_pic_window||
    owner->deadline_bus>UINT64_MAX/LAPIC_TIMER_BASE_TICKS)return false;
 windows_irq.lapic=active_apic.device.apic;
 struct lapic_timer *t=&windows_irq.lapic.timer;
 lapic_timer_init_guest(t,0);
 t->lvt=(3u<<16)|FTI_VECTOR;t->divide=0xb;t->initial=FTI_PERIOD_BUS;
 t->period=FTI_PERIOD_BUS*LAPIC_TIMER_BASE_TICKS;
 t->deadline=owner->deadline_bus*LAPIC_TIMER_BASE_TICKS;t->armed=true;
 cmos.rtc.calendar_writable=true;
 /* The processor delivers debug traps through the guest IDT. MOV DR
  * remains intercepted and each VM entry/exit switches the DR6 bank. */
 uint64_t bitmap;
 if(!rd(0x4004,&bitmap)||!(bitmap&2)||!irq_write(0,0x4004,bitmap&~UINT64_C(2)))return false;
 if(!win_tpr_bind(&windows_irq.shadow_page,&windows_irq.shadow,windows_irq.lapic.irq.tpr))return false;
#ifdef SYLE_M2_HOST_PARALLEL
 if(!win_bind_lists(0)||!win_enable_msr_bitmap())return false;
 if(!(host.caps.primary&(1u<<30))){
  if(!win_allow_native_pause())return false;
  windows_irq.native_pause=true;
 }
#endif
 if(!win_enable_paging(&windows_irq.native_paging))return false;
 windows_irq.active=true;
 return true;
}
static bool win_bsp_timer_poll(uint64_t now){
 struct guest_apic *a=&windows_irq.lapic;
 if(!guest_apic_poll(a,now))return false;
 if(a->timer.last_expirations&&!(a->timer.lvt&(1u<<16))&&(a->irq.svr&256))
  perf_queue("lapic_timer",a->timer.lvt&255,0);
 return true;
}
static bool win_bsp_lapic_register(unsigned off,bool write,uint32_t *value){
 uint64_t now;
 struct guest_apic_effect effect={0};
 if(!win_lapic_time(&now)||!win_bsp_timer_poll(now))return false;
 if(!firmware_lapic_register(&windows_irq.lapic,off,write,value,now,&effect))return false;
 if(write&&off==0x80){
  perf_priority("lapic_write",active_apic.device.apic.irq.tpr,windows_irq.lapic.irq.tpr,0);
  active_apic.device.apic.irq.tpr=windows_irq.lapic.irq.tpr;
  if(windows_irq.shadow)*windows_irq.shadow=windows_irq.lapic.irq.tpr;
 }
 if(effect.eoi)windows_irq.eois++;
 if(effect.level&&!ioapic_eoi(&windows_irq.io,effect.vector))return false;
 return true;
}
static bool win_ioapic_register(unsigned off,bool write,uint32_t *value){
 struct ioapic *io=&windows_irq.io;
 uint32_t v=*value;
 if(off==0&&write)v&=255;
 if(off==16&&io->selector==1&&write){
  /* The version register is read-only, including when probed by a write. */
 }else if(off==16&&(io->selector==0||io->selector==2)){
  if(write){if(io->selector==0)windows_irq.id=(v>>24)&15;}
  else v=(uint32_t)windows_irq.id<<24;
 }else if(off==16&&io->selector>=16&&io->selector<16+2*IOAPIC_PINS){
  unsigned pin=(io->selector-16)/2;
  if(io->selector&1){
   if(write)windows_irq.destination[pin]=v>>24;
   else v=(uint32_t)windows_irq.destination[pin]<<24;
  }else{
   if(write){
    unsigned delivery=v&0xf00;
    if((delivery&0x700)>0x100)return false;
    windows_irq.delivery[pin]=delivery;
    v&=~0xf00u;
   }
   if(write&&v==0x10000&&!io->pins[pin].remote_irr)io->pins[pin].low=v;
   else if(ioapic_mmio(io,off,4,write,&v)!=DEVICE_HANDLED)return false;
   if(!write)v|=windows_irq.delivery[pin];
  }
 }else if(off==16&&(io->selector<16||io->selector>=16+2*IOAPIC_PINS)&&io->selector!=1){
  v=0;
 }else if(ioapic_mmio(io,off,4,write,&v)!=DEVICE_HANDLED)return false;
 if(!write)*value=v;
 return true;
}
static bool win_irq_mmio(const struct fmm_memory *m,const struct fat_exit *e,uint64_t base,uint64_t g[15]){
 struct guest_mmio_mov mov;
 if(!firmware_device_mov(m,e,g,&mov,base)||mov.width!=4)return false;
 uint32_t value=mov.store_value;
 unsigned off=e->physical-base;
 if(base==0xfec00000){
  if((e->rip>>63)&&!win_irq_handoff())return false;
  if(!win_ioapic_register(off,mov.write,&value))return false;
 }else{
  if(!win_bsp_lapic_register(off,mov.write,&value))return false;
 }
 if(!mov.write&&!vcpu_reg_write(g,mov.reg,value))return false;
 return (!(e->rflags&0x10000)||wr(0x6820,e->rflags&~UINT64_C(0x10000)))&&wr(0x681e,mov.next_rip);
}
static bool win_nmi_before(struct guest_apic *apic,unsigned *injected){
 uint64_t pin,block,event;
 if(!rd(0x4000,&pin)||!(pin&(1u<<5))||!rd(0x4824,&block)||!rd(0x4016,&event))return false;
 if(!guest_apic_nmi_ready(block,event))return true;
 if(!wr(0x4016,UINT32_C(0x80000202)))return false;
 apic->nmi_pending=false;
 *injected=2;
 return true;
}
static void win_pmu_interrupt(struct lvn_context *cpu,struct guest_apic *apic){
 if(!cpu->pmu.pmi)return;
 cpu->pmu.pmi=false;
 uint32_t lvt=apic->lvt[2];
 if((lvt&(1u<<16))||!(apic->irq.svr&(1u<<8)))return;
 unsigned delivery=(lvt>>8)&7;
 if(delivery==4)apic->nmi_pending=true;
 else if(delivery||!guest_apic_enqueue(apic,lvt&255,false))return;
 if(apic==&windows_irq.lapic)perf_queue("pmu",delivery==4?2:lvt&255,0);
 apic->lvt[2]|=1u<<16;
}
static bool win_irq_before(unsigned *injected){
#ifdef SYLE_FIRMWARE_PERSISTENT
 pci_pt_deliver_pending();
#endif
 win_pmu_interrupt(&native,&windows_irq.lapic);
 uint8_t vector;uint64_t now,flags,block,entry;
 if(!win_ps2_poll())return false;
 if(!win_irq_line(4,linux_uart_irq_level(&disk_legacy.uart.uart)))return false;
 if(!win_irq_line(9,pci.pm.sci_enabled&&pci.pm.timer_irq_enabled&&pci.pm.timer_status))return false;
 windows_irq.lapic.irq.tpr=active_apic.device.apic.irq.tpr;
 if(!win_lapic_time(&now)||!win_bsp_timer_poll(now))return false;
 if(!win_tpr_threshold())return false;
 if(windows_irq.lapic.nmi_pending){
  if(!win_nmi_before(&windows_irq.lapic,injected))return false;
  if(*injected)return true;
 }
 if(!guest_apic_select(&windows_irq.lapic,&vector))return true;
 if(!rd(0x6820,&flags)||!rd(0x4824,&block)||!rd(0x4016,&entry))return false;
 if(entry||!(flags&512)||(block&3))return true;
 if(!wr(0x4016,0x80000000u|vector))return false;
 perf_irq_event("staged",vector,0,0);
 windows_irq.staged++;
 *injected=vector;
 return true;
}
