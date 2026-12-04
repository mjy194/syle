#include "../hvpp/vm/devices/ioapic.h"
#include "arch/x86/vmx/tpr_shadow.h"
#include "arch/x86/vmx/paging_controls.h"
/* The dispatcher serializes MMIO and IRQ changes while the vCPUs are stopped. */
#ifdef SYLE_M2_HOST_PARALLEL
static _Alignas(4096) uint8_t win_msr_bitmap[4096];
static bool win_bitmap_ready;
#endif
static bool win_irq_active(void){return firmware_vm.interrupts.active;}
/* VMX updates the priority byte on MOV CR8. MMIO accesses still exit
 * and use the same value. Interrupt selection and EOI stay in software. */
static uint64_t win_shadow_controls(uint64_t primary){
 return vmx_tpr_controls(primary);
}
/* Run guest paging operations locally when the VMX controls permit. */
static uint64_t win_native_paging_controls(void){
 uint64_t native=(1u<<9)|(1u<<16);
#ifdef SYLE_M2_HOST_PARALLEL
 native|=1u<<15;
#endif
 return native;
}
static uint64_t win_paging_primary(uint64_t primary){
 return vmx_paging_primary(primary,host_pool.bsp.host.caps.primary,win_native_paging_controls());
}
static bool win_paging_read(void *ctx,uint32_t field,uint64_t *value){(void)ctx;return rd(field,value);}
static bool win_enable_paging(bool *enabled){
 return vmx_enable_paging(enabled,host_pool.bsp.host.caps.cr4_fixed0,host_pool.bsp.host.caps.cr4_fixed1,
  host_pool.bsp.host.caps.primary,win_native_paging_controls(),0,win_paging_read,irq_write);
}
/* Import PGE without exposing VMXE. Admit the current page-table root
 * before any host software uses it to walk guest memory. */
static bool win_sync_paging(struct cpu_control_state *current){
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
 if(firmware_vm.bsp.native_paging)planned=win_paging_primary(planned);
 if(win_bsp_tsc.sequence)planned=(planned&~(UINT64_C(1)<<12))|8;
 if(firmware_vm.interrupts.native_pause)planned&=~(UINT64_C(1)<<30);
 return firmware_vm.bsp.tpr.value?win_shadow_controls(planned):planned;
}
/* The verified reference page and VMX use different fractional widths.
 * Use the conversion anchored by frc_sample, including this CPU's
 * guest TSC adjustment. Sequence invalidation restores RDTSC exits. */
static bool win_tsc_update(struct win_tsc_binding *binding,uint64_t adjustment,bool eligible){
 const uint64_t trap=UINT64_C(1)<<12,offset=UINT64_C(1)<<3,scale=UINT64_C(1)<<25;
 uint32_t sequence=0;
 if(eligible&&firmware_vm.interrupts.active&&!(host_pool.bsp.host.caps.primary&trap)&&(host_pool.bsp.host.caps.primary&(offset<<32))&&
    (host_pool.bsp.host.caps.secondary&(scale<<32))&&host_pool.reference_clock.vmx_multiplier&&
    m2_hv_ref_sequence_valid(host_pool.reference_clock.verified_sequence))sequence=host_pool.reference_clock.verified_sequence;
 if(binding->sequence==sequence&&(!sequence||binding->adjustment==adjustment))return true;
 uint64_t primary,secondary;
 if(!rd(0x4002,&primary)||!rd(0x401e,&secondary))return false;
 if(sequence){
  if(!wr(0x2032,host_pool.reference_clock.vmx_multiplier)||
     !wr(0x2010,host_pool.reference_clock.vmx_offset-firmware_vm.tsc.origin+adjustment)||
     !wr(0x401e,secondary|scale)||!wr(0x4002,(primary&~trap)|offset))return false;
 }else if(!wr(0x4002,(primary&~offset)|trap)||!wr(0x401e,secondary&~scale))return false;
 *binding=(struct win_tsc_binding){sequence,adjustment};
 return true;
}
static uint64_t win_tpr_allocate(void *ctx){(void)ctx;return pmm_alloc_page();}
static uint8_t *win_tpr_map(void *ctx,uint64_t page){(void)ctx;return paging_phys_to_virt(page);}
static bool win_tpr_read(void *ctx,uint32_t field,uint64_t *value){(void)ctx;return rd(field,value);}
static bool win_tpr_bind(struct vcpu_tpr_shadow *tpr,uint8_t priority){
 const struct vmx_tpr_ops ops={0,win_tpr_allocate,win_tpr_map,win_tpr_read,irq_write};
 return vmx_tpr_bind(tpr,host_pool.bsp.host.caps.primary,priority,&ops);
}
#ifdef SYLE_M2_HOST_PARALLEL
#include "firmware_windows_msr_switch.inc"
static bool win_enable_msr_bitmap(void){
 const uint32_t control=1u<<28;
 if(!(host_pool.bsp.host.caps.primary&((uint64_t)control<<32)))return true;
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
 if(firmware_vm.bsp.tpr.value){
  uint8_t tpr=*firmware_vm.bsp.tpr.value;
  perf_priority(source,firmware_vm.bsp.lapic.irq.tpr,tpr,0);
  firmware_vm.bsp.lapic.irq.tpr=tpr;
 }
}
static bool win_tpr_threshold(void){
 /* Parallel vCPUs recheck pending interrupts at bounded preemption exits.
  * The single-vCPU path also arms a hardware TPR threshold. */
 if(!firmware_vm.bsp.tpr.value)return true;
#ifdef SYLE_M2_DUAL_VCPU
 return true;
#else
 struct lapic unmasked=firmware_vm.bsp.lapic.irq;
 unmasked.tpr=0;
 uint8_t vector,threshold=0;
 if(lapic_select(&unmasked,&vector)&&(vector>>4)<=(firmware_vm.bsp.lapic.irq.tpr>>4))
  threshold=vector>>4;
 if(threshold==firmware_vm.bsp.tpr.threshold)return true;
 if(!irq_write(0,0x401c,threshold))return false;
 firmware_vm.bsp.tpr.threshold=threshold;
 return true;
#endif
}
#ifdef SYLE_M2_DUAL_VCPU
static struct guest_apic *firmware_lapic(unsigned id);
#endif
static bool win_io_enqueue(void *context,uint8_t vector){
 struct firmware_vm *vm=context;
 struct ioapic *io=&vm->devices.state->ioapic.io;
 for(unsigned pin=0;pin<IOAPIC_PINS;pin++){
  uint32_t low=io->pins[pin].low;
  if((low&0x10000)||(uint8_t)low!=vector)continue;
  unsigned destination=vm->devices.state->ioapic.destination[pin],delivery=vm->devices.state->ioapic.delivery[pin];
  bool level=(low&0x8000)!=0;
#ifdef SYLE_M2_DUAL_VCPU
#if defined(SYLE_M2_RUNTIME_SMP) || (defined(SYLE_M2_WINDOWS) && defined(SYLE_M2_HOST_PARALLEL))
  unsigned count=vm->vcpu_count;
#else
  unsigned count=SYLE_M2_VCPU_COUNT;
#endif
  struct guest_apic *lowest=0;
  for(unsigned id=0;id<count;id++){
   struct guest_apic *apic=id?&vm->aps[id-1].execution.lapic:&vm->bsp.lapic;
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
  if(lowest==&vm->bsp.lapic)perf_queue("ioapic_pin",vector,pin);
  return true;
#else
  if(destination!=255&&((delivery&0x800)?!guest_apic_logical_target(vm->bsp.lapic.dfr,vm->bsp.lapic.ldr,destination):destination!=0))return false;
  return guest_apic_enqueue(&vm->bsp.lapic,vector,level);
#endif
 }
 return false;
}
static void win_irq_reset(void){
 firmware_vm.interrupts=(__typeof__(firmware_vm.interrupts)){0};
 firmware_vm.bsp.native_paging=false;
 firmware_vm.bsp.tpr=(struct vcpu_tpr_shadow){0};
 firmware_vm.devices.state->ioapic=(struct routed_ioapic_state){
#ifdef SYLE_M2_DUAL_VCPU
 .id=FW_CPU_COUNT
#else
 .id=1
#endif
 };
 ioapic_init_guest(&firmware_vm.devices.state->ioapic.io,win_io_enqueue,&firmware_vm);
}
static bool firmware_irq_line(struct firmware_vm *vm,unsigned pin,bool asserted){
 return ioapic_set_irq(&vm->devices.state->ioapic.io,pin,asserted);
}
#include "../include/syle/host_i8042.h"
static uint8_t win_ps2_in(uint16_t port){
 return port==0x64?host_i8042_status():host_i8042_read_data();
}
static bool win_ps2_out(uint16_t port,uint8_t value){
 if(port==0x64)return host_i8042_write_command(value);
 return host_i8042_write_data(value);
}
#include "firmware_windows_ps2.inc"
static bool win_lapic_time(uint64_t *now){
 uint64_t origin=firmware_vm.bsp.firmware_apic.clock.timer.origin;
 if(firmware_vm.bsp.firmware_apic.reference<origin||firmware_vm.bsp.firmware_apic.reference-origin>UINT64_MAX/(10*LAPIC_TIMER_BASE_TICKS))return false;
 *now=(firmware_vm.bsp.firmware_apic.reference-origin)*(10*LAPIC_TIMER_BASE_TICKS);
 return true;
}
static bool win_irq_handoff(void){
 if(firmware_vm.interrupts.active)return true;
 if(!firmware_lapic_prepare_handoff(&firmware_vm.bsp.lapic,&firmware_vm.bsp.firmware_apic.device.apic,
    &firmware_vm.bsp.irq_session,firmware_vm.bsp.firmware_apic.clock.timer.origin,
    firmware_vm.bsp.irq_window.armed||firmware_vm.bsp.legacy_pic.runtime.inflight||firmware_vm.bsp.legacy_pic.window))return false;
 firmware_vm.devices.state->rtc.rtc.calendar_writable=true;
 /* The processor delivers debug traps through the guest IDT. MOV DR
  * remains intercepted and each VM entry/exit switches the DR6 bank. */
 uint64_t bitmap;
 if(!rd(0x4004,&bitmap)||!(bitmap&2)||!irq_write(0,0x4004,bitmap&~UINT64_C(2)))return false;
 if(!win_tpr_bind(&firmware_vm.bsp.tpr,firmware_vm.bsp.lapic.irq.tpr))return false;
#ifdef SYLE_M2_HOST_PARALLEL
 if(!win_bind_lists(0)||!win_enable_msr_bitmap())return false;
 if(!(host_pool.bsp.host.caps.primary&(1u<<30))){
  if(!win_allow_native_pause())return false;
  firmware_vm.interrupts.native_pause=true;
 }
#endif
 if(!win_enable_paging(&firmware_vm.bsp.native_paging))return false;
 firmware_vm.interrupts.active=true;
 return true;
}
static bool win_bsp_timer_poll(uint64_t now){
 struct guest_apic *a=&firmware_vm.bsp.lapic;
 if(!guest_apic_poll(a,now))return false;
 if(a->timer.last_expirations&&!(a->timer.lvt&(1u<<16))&&(a->irq.svr&256))
  perf_queue("lapic_timer",a->timer.lvt&255,0);
 return true;
}
static bool win_bsp_lapic_register(unsigned off,bool write,uint32_t *value){
 uint8_t old_tpr=firmware_vm.bsp.lapic.irq.tpr;
 (void)old_tpr; /* Telemetry may be disabled. */
 uint64_t now;
 struct guest_apic_effect effect={0};
 if(!win_lapic_time(&now)||!win_bsp_timer_poll(now))return false;
 if(!firmware_lapic_register(&firmware_vm.bsp.lapic,off,write,value,now,&effect))return false;
 if(write&&off==0x80){
  perf_priority("lapic_write",old_tpr,firmware_vm.bsp.lapic.irq.tpr,0);
  if(firmware_vm.bsp.tpr.value)*firmware_vm.bsp.tpr.value=firmware_vm.bsp.lapic.irq.tpr;
 }
 if(effect.eoi)firmware_vm.interrupts.eois++;
 if(effect.level&&!ioapic_eoi(&firmware_vm.devices.state->ioapic.io,effect.vector))return false;
 return true;
}
static bool win_ioapic_register(unsigned off,bool write,uint32_t *value){
 struct ioapic *io=&firmware_vm.devices.state->ioapic.io;
 uint32_t v=*value;
 if(off==0&&write)v&=255;
 if(off==16&&io->selector==1&&write){
  /* The version register is read-only, including when probed by a write. */
 }else if(off==16&&(io->selector==0||io->selector==2)){
  if(write){if(io->selector==0)firmware_vm.devices.state->ioapic.id=(v>>24)&15;}
  else v=(uint32_t)firmware_vm.devices.state->ioapic.id<<24;
 }else if(off==16&&io->selector>=16&&io->selector<16+2*IOAPIC_PINS){
  unsigned pin=(io->selector-16)/2;
  if(io->selector&1){
   if(write)firmware_vm.devices.state->ioapic.destination[pin]=v>>24;
   else v=(uint32_t)firmware_vm.devices.state->ioapic.destination[pin]<<24;
  }else{
   if(write){
    unsigned delivery=v&0xf00;
    if((delivery&0x700)>0x100)return false;
    firmware_vm.devices.state->ioapic.delivery[pin]=delivery;
    v&=~0xf00u;
   }
   if(write&&v==0x10000&&!io->pins[pin].remote_irr)io->pins[pin].low=v;
   else if(ioapic_mmio(io,off,4,write,&v)!=DEVICE_HANDLED)return false;
   if(!write)v|=firmware_vm.devices.state->ioapic.delivery[pin];
  }
 }else if(off==16&&(io->selector<16||io->selector>=16+2*IOAPIC_PINS)&&io->selector!=1){
  v=0;
 }else if(ioapic_mmio(io,off,4,write,&v)!=DEVICE_HANDLED)return false;
 if(!write)*value=v;
 return true;
}
static bool win_irq_mmio(const struct fmm_memory *m,const struct fat_exit *e,uint64_t base,uint64_t g[15]){
 struct guest_mmio_mov mov;
 if(!firmware_device_mov(m,e,g,&mov,base,4))return false;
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
static bool win_nmi_before(struct firmware_vcpu_execution *execution,unsigned *injected){
 uint64_t pin,block,event;
 if(!rd(0x4000,&pin)||!(pin&(1u<<5))||!rd(0x4824,&block)||!rd(0x4016,&event))return false;
 if(!guest_apic_nmi_ready(block,event))return true;
 if(!vcpu_event_stage_nmi(&execution->event_commit,&execution->lapic,0,pic_write))return false;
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
 if(apic==&firmware_vm.bsp.lapic)perf_queue("pmu",delivery==4?2:lvt&255,0);
 apic->lvt[2]|=1u<<16;
}
static bool win_irq_before(unsigned *injected){
#ifdef SYLE_FIRMWARE_PERSISTENT
 pci_pt_deliver_pending();
#endif
 win_pmu_interrupt(&firmware_vm.bsp.native,&firmware_vm.bsp.lapic);
 uint8_t vector;uint64_t now,flags,block,entry;
 if(!win_ps2_poll())return false;
 if(!firmware_irq_line(&firmware_vm,4,linux_uart_irq_level(&firmware_vm.devices.state->legacy.uart.uart)))return false;
 if(!firmware_irq_line(&firmware_vm,9,firmware_vm.devices.state->pci.pm.sci_enabled&&firmware_vm.devices.state->pci.pm.timer_irq_enabled&&firmware_vm.devices.state->pci.pm.timer_status))return false;
 if(!win_lapic_time(&now)||!win_bsp_timer_poll(now))return false;
 if(!win_tpr_threshold())return false;
 if(firmware_vm.bsp.lapic.nmi_pending){
  if(!win_nmi_before(&firmware_vm.bsp,injected))return false;
  if(*injected)return true;
 }
 if(!guest_apic_select(&firmware_vm.bsp.lapic,&vector))return true;
 if(!rd(0x6820,&flags)||!rd(0x4824,&block)||!rd(0x4016,&entry))return false;
 if(entry||!(flags&512)||(block&3))return true;
 if(!vcpu_event_stage_irq(&firmware_vm.bsp.event_commit,&firmware_vm.bsp.lapic,vector,0,pic_write))return false;
 perf_irq_event("staged",vector,0,0);
 firmware_vm.interrupts.staged++;
 *injected=vector;
 return true;
}
