#include "ioapic.h"
/* Single physical destination (BSP APIC ID 0). MMIO and IRQ changes occur
 * while the vCPU is stopped, including the handoff from the firmware timer. */
static struct {
 struct ioapic io;
 struct guest_apic lapic;
 uint64_t staged,accepted,eois;
 bool active;
 uint64_t shadow_page;
 volatile uint8_t *shadow;
 uint8_t threshold;
 uint8_t id,destination[IOAPIC_PINS];
 uint16_t delivery[IOAPIC_PINS];
} windows_irq;
static bool win_irq_active(void){return windows_irq.active;}
/* VMX updates the priority byte on MOV CR8. MMIO accesses still exit
 * and use the same value. Interrupt selection and EOI stay in software. */
static uint64_t win_shadow_controls(uint64_t primary){
 return (primary&~(UINT64_C(3)<<19))|(UINT64_C(1)<<21);
}
static uint64_t win_primary_controls(uint64_t planned){
 return windows_irq.shadow?win_shadow_controls(planned):planned;
}
static bool win_tpr_start(void){
 if((host.caps.primary&(3u<<19))||!(host.caps.primary&(UINT64_C(1)<<53)))return true;
 uint64_t primary;
 if(!rd(0x4002,&primary))return false;
 windows_irq.shadow_page=pmm_alloc_page();
 if(!windows_irq.shadow_page)return false;
 uint8_t *page=paging_phys_to_virt(windows_irq.shadow_page);
 if(!page)return false;
 for(unsigned i=0;i<4096;i++)page[i]=0;
 page[0x80]=windows_irq.lapic.irq.tpr;
 if(!irq_write(0,0x2012,windows_irq.shadow_page)||!irq_write(0,0x401c,0)||
    !irq_write(0,0x4002,win_shadow_controls(primary)))return false;
 windows_irq.shadow=page+0x80;
 return true;
}
static void win_tpr_readback(void){
 if(windows_irq.shadow)
  active_apic.device.apic.irq.tpr=windows_irq.lapic.irq.tpr=*windows_irq.shadow;
}
static bool win_tpr_threshold(void){
 if(!windows_irq.shadow)return true;
 struct lapic unmasked=windows_irq.lapic.irq;
 unmasked.tpr=0;
 uint8_t vector,threshold=0;
 if(lapic_select(&unmasked,&vector)&&(vector>>4)<=(windows_irq.lapic.irq.tpr>>4))
  threshold=vector>>4;
 if(threshold==windows_irq.threshold)return true;
 if(!irq_write(0,0x401c,threshold))return false;
 windows_irq.threshold=threshold;
 return true;
}
static bool win_io_enqueue(void *context,uint8_t vector){
 struct ioapic *io=context;
 bool level=false;
 for(unsigned i=0;i<IOAPIC_PINS;i++)
  if(!(io->pins[i].low&0x10000)&&(uint8_t)io->pins[i].low==vector){
   uint8_t dest=windows_irq.destination[i];
   if(windows_irq.delivery[i]&0x800){
    if(dest!=255&&!(dest&(windows_irq.lapic.ldr>>24)))return false;
   }else if(dest&&dest!=255)return false;
   level=(io->pins[i].low&0x8000)!=0;
  }
 return guest_apic_enqueue(&windows_irq.lapic,vector,level);
}
static void win_irq_reset(void){
 windows_irq=(__typeof__(windows_irq)){.id=1};
 ioapic_init_guest(&windows_irq.io,win_io_enqueue,&windows_irq.io);
}
static bool win_irq_line(unsigned pin,bool asserted){
 return ioapic_set_irq(&windows_irq.io,pin,asserted);
}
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
 if(!win_tpr_start())return false;
 windows_irq.active=true;
 return true;
}
static bool win_irq_mmio(const struct fmm_memory *m,const struct fat_exit *e,uint64_t base){
 struct guest_mmio_mov mov;
 if(!firmware_device_mov(m,e,native.gpr,&mov,base)||mov.width!=4)return false;
 uint32_t value=mov.store_value;
 unsigned off=e->physical-base;
 if(base==0xfec00000){
  struct ioapic *io=&windows_irq.io;
  if((e->rip>>63)&&!win_irq_handoff())return false;
  if(off==0&&mov.write)value&=255;
  if(off==16&&io->selector==1&&mov.write){
   /* The version register is read-only, including when probed by a write. */
  }else if(off==16&&(io->selector==0||io->selector==2)){
   if(mov.write){if(io->selector==0)windows_irq.id=(value>>24)&15;}
   else value=(uint32_t)windows_irq.id<<24;
  }else if(off==16&&io->selector>=16&&io->selector<16+2*IOAPIC_PINS){
   unsigned pin=(io->selector-16)/2;
   if(io->selector&1){
    if(mov.write)windows_irq.destination[pin]=value>>24;
    else value=(uint32_t)windows_irq.destination[pin]<<24;
   }else{
    if(mov.write){
     unsigned delivery=value&0xf00;
     /* Fixed and lowest-priority select the same single destination. */
     if((delivery&0x700)>0x100)return false;
     windows_irq.delivery[pin]=delivery;
     value&=~0xf00u;
    }
    if(mov.write&&value==0x10000&&!io->pins[pin].remote_irr)io->pins[pin].low=value;
    else if(ioapic_mmio(io,off,4,mov.write,&value)!=DEVICE_HANDLED)return false;
    if(!mov.write)value|=windows_irq.delivery[pin];
   }
  }else if(off==16&&(io->selector<16||io->selector>=16+2*IOAPIC_PINS)&&io->selector!=1){
   value=0;
  }else if(ioapic_mmio(io,off,4,mov.write,&value)!=DEVICE_HANDLED)return false;
 }else{
  uint64_t now;
  struct guest_apic_effect effect={0};
  if(!win_lapic_time(&now)||!guest_apic_poll(&windows_irq.lapic,now))return false;
  if(mov.write&&(off==0x330||off==0x340||off==0x2f0)){
   /* The guest can configure these LVT entries. There are no thermal,
    * performance-counter or corrected-MCA events in this CPU profile. */
   if(value&~0x117ffu)return false;
   if(!(windows_irq.lapic.irq.svr&0x100))value|=1u<<16;
   windows_irq.lapic.lvt[off==0x2f0?0:off==0x330?1:2]=value&~0x1000u;
  }else if(!firmware_lapic_register(&windows_irq.lapic,off,mov.write,&value,now,&effect))return false;
  if(mov.write&&off==0x80){
   active_apic.device.apic.irq.tpr=windows_irq.lapic.irq.tpr;
   if(windows_irq.shadow)*windows_irq.shadow=windows_irq.lapic.irq.tpr;
  }
  if(effect.eoi)windows_irq.eois++;
  if(effect.level&&!ioapic_eoi(&windows_irq.io,effect.vector))return false;
 }
 if(!mov.write&&!reg_write(mov.reg,value))return false;
 return (!(e->rflags&0x10000)||wr(0x6820,e->rflags&~UINT64_C(0x10000)))&&wr(0x681e,mov.next_rip);
}
static bool win_irq_before(unsigned *injected){
 uint8_t vector;uint64_t now,flags,block,entry;
 if(!win_irq_line(9,pci.pm.sci_enabled&&pci.pm.timer_irq_enabled&&pci.pm.timer_status))return false;
 windows_irq.lapic.irq.tpr=active_apic.device.apic.irq.tpr;
 if(!win_lapic_time(&now)||!guest_apic_poll(&windows_irq.lapic,now))return false;
 if(!win_tpr_threshold())return false;
 if(!guest_apic_select(&windows_irq.lapic,&vector))return true;
 if(!rd(0x6820,&flags)||!rd(0x4824,&block)||!rd(0x4016,&entry)||entry)return false;
 if(!(flags&512)||(block&3))return true;
 if(!wr(0x4016,0x80000000u|vector))return false;
 windows_irq.staged++;
 *injected=vector;
 return true;
}
