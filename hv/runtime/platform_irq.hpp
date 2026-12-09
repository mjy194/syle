#ifndef SYLE_HV_RUNTIME_PLATFORM_IRQ_HPP
#define SYLE_HV_RUNTIME_PLATFORM_IRQ_HPP

/* HPET clock, IOAPIC/TPR shadow, PS/2, MSR list, and PCI passthrough platform bridges. */

#if defined(SYLE_GUEST_SMP) || defined(SYLE_WINDOWS_GUEST)
#ifdef SYLE_WINDOWS_GUEST
/* Dispatch runs on the coordinator even when an AP owns the VMCS.
 * Times are handler wall time on the 10 MHz reference (exclude guest execution). */
#define SYLE_WINDOWS_EXIT_PROFILE
static struct {uint64_t count,ticks;} win_exit_profile[2];
static bool win_profile_hpet;
static uint64_t win_profile_start(uint64_t reason){
 struct lhc_sample t;
 win_profile_hpet=false;
 if(reason!=40&&reason!=48)return 0;
 return clock_source.sample(clock_source.ctx,&t)?t.tsc:0;
}
static void win_profile_end(uint64_t reason,uint64_t start){
 struct lhc_sample t;
 if(!start||(reason!=40&&!win_profile_hpet)||!clock_source.sample(clock_source.ctx,&t)||t.tsc<start)return;
 unsigned kind=reason==40?1:0;
 win_exit_profile[kind].count++;win_exit_profile[kind].ticks+=t.tsc-start;
}
#endif
#include "../../hvpp/vm/vcpu/lapic_register.h"
#include "../../hvpp/vm/hpet_runtime.h"
static bool firmware_device_mov(const struct fmm_memory *m,const struct fat_exit *e,
                              const uint64_t *g,struct guest_mmio_mov *mov,uint64_t base,
                              unsigned max_width){
 struct syle_device_mov_exit ex={e->rip,e->rsp,e->linear,e->physical,e->qualification,e->blocking,e->pending_debug,e->dr7,e->ds_base,e->es_base,e->ss_base,e->reason,e->entry_event,e->vectoring};
 return syle_device_mov_decode_and_validate(host_pool.bsp.host.vmcs.page!=0,&ex,g,mov,base,max_width,m);
}
#ifdef SYLE_WINDOWS_GUEST
#include "../../hvpp/vm/devices/ioapic.h"
extern "C" {
#include "../arch/x86/vmx/tpr_shadow.h"
}
extern "C" {
#include "../arch/x86/vmx/paging_controls.h"
}
/* The dispatcher serializes MMIO and IRQ changes while the vCPUs are stopped. */
#ifdef SYLE_HOST_PARALLEL
#include "../../hvpp/hv/abi/msr_list.h"
#endif
static bool win_irq_active(void){return firmware_vm.interrupts.active;}
/* VMX updates the priority byte on MOV CR8. MMIO accesses still exit
 * and use the same value. Interrupt selection and EOI stay in software. */
static uint64_t win_native_paging_controls(void){
#ifdef SYLE_HOST_PARALLEL
 return syle_girq_native_paging_controls(true);
#else
 return syle_girq_native_paging_controls(false);
#endif
}
static bool win_enable_paging(bool *enabled){
 return vmx_enable_paging(enabled,host_pool.bsp.host.caps.cr4_fixed0,host_pool.bsp.host.caps.cr4_fixed1,
  host_pool.bsp.host.caps.primary,win_native_paging_controls(),0,rd_ctx,irq_write);
}
/* Import PGE without exposing VMXE. Admit the current page-table root
 * before any host software uses it to walk guest memory. */
#ifdef SYLE_HOST_PARALLEL
static bool win_ram_page_ok(void *ctx,uint64_t page){(void)ctx;return fwm_ram_range(page,4096);}
#endif
static bool win_sync_paging(struct cpu_control_state *current){
#ifdef SYLE_HOST_PARALLEL
 return syle_girq_sync_paging(&current->cr3,&current->cr4,true,0,rd_ctx,win_ram_page_ok);
#else
 return syle_girq_sync_paging(0,&current->cr4,false,0,rd_ctx,0);
#endif
}
static uint64_t win_primary_controls(uint64_t planned){
 bool msr=false;
#ifdef SYLE_HOST_PARALLEL
 msr=syle_msr_bitmap_ready();
#endif
 return syle_girq_primary_controls(planned,host_pool.bsp.host.caps.primary,win_native_paging_controls(),
  msr,firmware_vm.bsp.native_paging,win_bsp_tsc.sequence!=0,firmware_vm.interrupts.native_pause,
  firmware_vm.bsp.tpr.value!=0);
}
/* The verified reference page and VMX use different fractional widths.
 * Use the conversion anchored by frc_sample, including this CPU's
 * guest TSC adjustment. Sequence invalidation restores RDTSC exits. */
static bool win_tsc_update(struct win_tsc_binding *binding,uint64_t adjustment,bool eligible){
 const uint64_t cp=host_pool.bsp.host.caps.primary,cs=host_pool.bsp.host.caps.secondary;
 const uint64_t trap=UINT64_C(1)<<12,offset=UINT64_C(1)<<3,scale=UINT64_C(1)<<25;
 const uint64_t multiplier=host_pool.reference_clock.vmx_multiplier;
 const uint32_t sequence=host_pool.reference_clock.verified_sequence;
 const bool active=firmware_vm.interrupts.active;
 bool verified=eligible&&active&&!(cp&trap)&&(cp&(offset<<32))&&(cs&(scale<<32))&&multiplier&&
               m2_hv_ref_sequence_valid(sequence);
 return syle_girq_tsc_update(&binding->sequence,&binding->adjustment,adjustment,eligible,active,cp,cs,
  multiplier,host_pool.reference_clock.vmx_offset,firmware_vm.tsc.origin,sequence,verified,0,rd_ctx,irq_write);
}
static uint64_t win_tpr_allocate(void *ctx){(void)ctx;return pmm_alloc_page();}
static uint8_t *win_tpr_map(void *ctx,uint64_t page){(void)ctx;return static_cast<uint8_t *>(paging_phys_to_virt(page));}
static bool win_tpr_bind(struct vcpu_tpr_shadow *tpr,uint8_t priority){
 const struct vmx_tpr_ops ops={0,win_tpr_allocate,win_tpr_map,rd_ctx,irq_write};
 return vmx_tpr_bind(tpr,host_pool.bsp.host.caps.primary,priority,&ops);
}
#ifdef SYLE_HOST_PARALLEL
static uint64_t win_slice;
static struct syle_msr_list win_lists[FW_CPU_CAPACITY];
#ifdef SYLE_NESTED_VMX
static bool win_msr_list_info(unsigned id,uint64_t *guest_pa,uint64_t *host_pa){
 return id<FW_CPU_COUNT&&syle_msr_list_info(&win_lists[id],guest_pa,host_pa);
}
#endif
static uint64_t win_msr_page_alloc(void *ctx){(void)ctx;return pmm_alloc_page();}
static void *win_msr_page_map(void *ctx,uint64_t page){(void)ctx;return paging_phys_to_virt(page);}
static bool win_bind_lists(unsigned id){
 const struct syle_msr_list_ops ops={0,win_msr_page_alloc,win_msr_page_map,irq_write};
 return syle_msr_list_bind_cpu(win_lists,FW_CPU_COUNT,id,&ops);
}
static enum lvs_result win_switch_run(unsigned id,struct lvs_state *s,const struct lvs_ops *o){
 return syle_msr_list_run_cpu(win_lists,FW_CPU_COUNT,id,win_slice,s,o);
}
static bool win_enable_msr_bitmap(void){
 return syle_msr_bitmap_enable(host_pool.bsp.host.caps.primary,0,rd_ctx,irq_write);
}
static bool win_allow_native_pause(void){
 return syle_allow_native_pause(0,rd_ctx,irq_write);
}
#endif
static void win_girq_priority(void *ctx,const char *source,uint8_t old,uint8_t next){
 (void)ctx;(void)source;(void)old;(void)next;perf_priority(source,old,next,0);
}
static void win_tpr_readback(const char *source){
 syle_girq_tpr_readback(&firmware_vm.bsp.lapic,firmware_vm.bsp.tpr.value,source,0,win_girq_priority);
}
static bool win_tpr_threshold(void){
#ifdef SYLE_GUEST_SMP
 const bool smp=true;
#else
 const bool smp=false;
#endif
 return syle_girq_tpr_threshold(&firmware_vm.bsp.lapic,firmware_vm.bsp.tpr.value,
  &firmware_vm.bsp.tpr.threshold,smp,0,irq_write);
}
#ifdef SYLE_GUEST_SMP
static struct guest_apic *firmware_lapic(unsigned id);
#endif
static struct guest_apic *win_girq_apic(void *context,unsigned id){
 auto *vm=static_cast<struct firmware_vm *>(context);
#ifdef SYLE_GUEST_SMP
 return id?&vm->aps[id-1].execution.lapic:&vm->bsp.lapic;
#else
 return id?0:&vm->bsp.lapic;
#endif
}
static void win_girq_on_bsp(void *context,uint8_t vector,unsigned pin){
 (void)context;(void)vector;(void)pin;perf_queue("ioapic_pin",vector,pin);
}
static bool win_io_enqueue(void *context,uint8_t vector){
 auto *vm=static_cast<struct firmware_vm *>(context);
#ifdef SYLE_GUEST_SMP
 const bool smp=true;
#if defined(SYLE_RUNTIME_SMP) || defined(SYLE_HOST_PARALLEL)
 const unsigned count=vm->vcpu_count;
#else
 const unsigned count=SYLE_GUEST_VCPU_COUNT;
#endif
#else
 const bool smp=false;
 const unsigned count=1;
#endif
 return syle_girq_ioapic_enqueue(&vm->devices->state->ioapic,vector,count,smp,vm,win_girq_apic,win_girq_on_bsp);
}
static void win_irq_reset(void){
 firmware_vm.interrupts=(__typeof__(firmware_vm.interrupts)){};
 firmware_vm.bsp.native_paging=false;
 firmware_vm.bsp.tpr=(struct vcpu_tpr_shadow){};
 firmware_vm.devices->state->ioapic={};
#ifdef SYLE_GUEST_SMP
 firmware_vm.devices->state->ioapic.id=static_cast<uint8_t>(FW_CPU_COUNT);
#else
 firmware_vm.devices->state->ioapic.id=1;
#endif
 ioapic_init_guest(&firmware_vm.devices->state->ioapic.io,win_io_enqueue,&firmware_vm);
}
static bool firmware_irq_line(struct firmware_vm *vm,unsigned pin,bool asserted){
 return ioapic_set_irq(&vm->devices->state->ioapic.io,pin,asserted);
}
#include "../../hvpp/vm/devices/ps2_controller.h"
#include "../../hvpp/vm/devices/ps2_runtime.h"
static void win_ps2_reset(void){ps2_controller_reset(&firmware_vm.devices->state->ps2);}
static bool ps2_clear_irqs(void *ctx){
 (void)ctx;return !firmware_vm.interrupts.active||(firmware_irq_line(&firmware_vm,1,false)&&firmware_irq_line(&firmware_vm,12,false));
}
static bool ps2_set_irq(void *ctx,unsigned pin,bool high){return firmware_irq_line(static_cast<struct firmware_vm *>(ctx),pin,high);}
static bool ps2_observe(void){
#ifdef SYLE_BOOT_PERF
 return true;
#else
 return false;
#endif
}
static bool win_ps2_poll(void){
 const struct ps2_controller_ops ops=syle_ps2_host_ops(0,ps2_clear_irqs);
 return syle_ps2_runtime_poll(&firmware_vm.devices->state->ps2,&ops,firmware_vm.bsp.firmware_apic.reference,
  ps2_observe(),&firmware_vm.devices->state->ioapic,&firmware_vm,ps2_set_irq);
}
static bool win_lapic_time(uint64_t *now){
 return syle_girq_lapic_time(firmware_vm.bsp.firmware_apic.reference,
                             firmware_vm.bsp.firmware_apic.clock.timer.origin,now);
}
static bool win_handoff_lapic_cb(void *c){
 (void)c;return firmware_lapic_prepare_handoff(&firmware_vm.bsp.lapic,&firmware_vm.bsp.firmware_apic.device.apic,
  &firmware_vm.bsp.irq_session,firmware_vm.bsp.firmware_apic.clock.timer.origin,
  firmware_vm.bsp.irq_window.armed||firmware_vm.bsp.legacy_pic.runtime.inflight||firmware_vm.bsp.legacy_pic.window);
}
static bool win_handoff_tpr_cb(void *c){(void)c;return win_tpr_bind(&firmware_vm.bsp.tpr,firmware_vm.bsp.lapic.irq.tpr);}
#ifdef SYLE_HOST_PARALLEL
static bool win_handoff_lists_cb(void *c){(void)c;return win_bind_lists(0);}
static bool win_handoff_msrbmp_cb(void *c){(void)c;return win_enable_msr_bitmap();}
static bool win_handoff_pause_cb(void *c){(void)c;return win_allow_native_pause();}
#endif
static bool win_handoff_paging_cb(void *c){(void)c;return win_enable_paging(&firmware_vm.bsp.native_paging);}
static bool win_irq_handoff(void){
 struct syle_girq_handoff_ops ops{};
 ops.active=&firmware_vm.interrupts.active;
 ops.rtc_calendar_writable=&firmware_vm.devices->state->rtc.rtc.calendar_writable;
 ops.native_pause=&firmware_vm.interrupts.native_pause;
#ifdef SYLE_HOST_PARALLEL
 ops.host_parallel=true;
 ops.msr_bitmap_enabled=syle_mach_active_profile()->msr_bmp;
 ops.host_pause_exit_cap=(host_pool.bsp.host.caps.primary&(1u<<30))!=0;
 ops.bind_msr_lists=win_handoff_lists_cb;
 ops.enable_msr_bitmap=win_handoff_msrbmp_cb;
 ops.allow_native_pause=win_handoff_pause_cb;
#endif
 ops.prepare_lapic=win_handoff_lapic_cb;
 ops.rd=rd;
 ops.irq_wr=irq_write;
 ops.bind_tpr=win_handoff_tpr_cb;
 ops.enable_paging=win_handoff_paging_cb;
 return syle_girq_handoff(&ops);
}
static void win_girq_timer(void *ctx,uint8_t vector){
 (void)ctx;(void)vector;perf_queue("lapic_timer",vector,0);
}
static bool win_bsp_lapic_register(unsigned off,bool write,uint32_t *value){
 uint64_t now;
 if(!win_lapic_time(&now))return false;
 return syle_girq_bsp_lapic_register(&firmware_vm.bsp.lapic,&firmware_vm.devices->state->ioapic,
  firmware_vm.bsp.tpr.value,&firmware_vm.interrupts.eois,now,off,write,value,0,win_girq_timer,win_girq_priority);
}
static bool win_irq_handoff_cb(void *ctx){(void)ctx;return win_irq_handoff();}
static bool win_bsp_lapic_reg_cb(void *ctx,unsigned off,bool write,uint32_t *val){
 (void)ctx;return win_bsp_lapic_register(off,write,val);
}
static bool win_irq_mmio(const struct fmm_memory *m,const struct fat_exit *e,uint64_t base,uint64_t g[15]){
 const struct syle_device_mov_exit ex={e->rip,e->rsp,e->linear,e->physical,e->qualification,e->blocking,e->pending_debug,e->dr7,e->ds_base,e->es_base,e->ss_base,e->reason,e->entry_event,e->vectoring};
 return syle_girq_irq_mmio(host_pool.bsp.host.vmcs.page!=0,m,&ex,base,g,e->rflags,
                           &firmware_vm.devices->state->ioapic,0,win_irq_handoff_cb,win_bsp_lapic_reg_cb,pic_write);
}
#ifdef SYLE_GUEST_SMP
static bool win_nmi_before(struct firmware_vcpu_execution *execution,unsigned *injected){
 return syle_girq_nmi_before(&execution->event_commit,&execution->lapic,injected,0,rd_ctx,pic_write);
}
#endif
static void win_girq_pmu(void *ctx,uint8_t vector){(void)ctx;(void)vector;perf_queue("pmu",vector,0);}
#ifdef SYLE_GUEST_SMP
static void win_pmu_interrupt(struct lvn_context *cpu,struct guest_apic *apic){
 syle_girq_pmu_interrupt(&cpu->pmu.pmi,apic,apic==&firmware_vm.bsp.lapic,0,win_girq_pmu);
}
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
static void win_girq_pci(void *ctx){(void)ctx;pci_pt_deliver_pending();}
#endif
static bool win_girq_ps2(void *ctx){(void)ctx;return win_ps2_poll();}
static bool win_girq_threshold(void *ctx){(void)ctx;return win_tpr_threshold();}
static void win_girq_staged(void *ctx,uint8_t vector){(void)ctx;(void)vector;perf_irq_event("staged",vector,0,0);}
static bool win_irq_before(unsigned *injected){
 struct syle_girq_before_ops ops{};
 ops.bsp_apic=&firmware_vm.bsp.lapic;
 ops.bsp_commit=&firmware_vm.bsp.event_commit;
 ops.staged_counter=&firmware_vm.interrupts.staged;
 ops.pmi_flag=&firmware_vm.bsp.native.pmu.pmi;
#ifdef SYLE_FIRMWARE_PERSISTENT
 ops.deliver_pci_pt=win_girq_pci;
#endif
 ops.on_pmu_queue=win_girq_pmu;
 ops.poll_ps2=win_girq_ps2;
 ops.devices=firmware_vm.devices->state;
 ops.irq_line=ioapic_set_irq;
 ops.sample_bsp_timer=win_lapic_time;
 ops.on_timer_queue=win_girq_timer;
 ops.update_tpr_threshold=win_girq_threshold;
 ops.vmread=rd_ctx;
 ops.vmwrite=pic_write;
 ops.on_staged=win_girq_staged;
 return syle_girq_before(&ops,injected);
}
#endif
static struct syle_hpet_clock_io firmware_hpet_clock(const struct firmware_vm *vm){
 struct syle_hpet_clock_io _ret{};
 _ret.source=&clock_source;
 _ret.epoch=vm->bsp.firmware_apic.epoch;
 _ret.reference=vm->bsp.firmware_apic.reference;
#ifdef SYLE_WINDOWS_GUEST
 _ret.irq_line=ioapic_set_irq;
 _ret.observed=&win_profile_hpet;
#endif
 return _ret;
}
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
#include "../../hvpp/vm/devices/pci_pt_access.h"
static struct syle_pci_pt_failure pci_pt_failure;
static bool native_pci_pt_access(void *ctx,uint64_t a,unsigned w,bool io,bool wr,uint64_t *v){
 (void)ctx;return syle_pci_pt_checked_access(a,w,io,wr,v,pci_pt_access);
}
static size_t firmware_pci_pt_io_fetch(void *ctx,uint64_t rip,uint8_t b[15]){(void)ctx;return io_instruction_fetch(rip,b);}
static struct syle_pci_pt_access_io firmware_pci_pt_io(void){
 return (struct syle_pci_pt_access_io){0,
#ifdef SYLE_WINDOWS_GUEST
  WIN_PHYS_PAGE_MASK,true,
#else
  0,false,
#endif
  native_pci_pt_access,pic_write,firmware_pci_pt_io_fetch};
}
#ifdef SYLE_WINDOWS_GUEST
static void pci_pt_failure_tail(void){struct syle_pci_pt_access_io io=firmware_pci_pt_io();syle_pci_pt_failure_tail(&pci_pt_failure,&io);}
#endif
[[maybe_unused]] static bool pci_pt_mmio_failed(unsigned stage,const struct fmm_memory *m,const struct fat_exit *e){struct syle_pci_pt_access_io io=firmware_pci_pt_io();return syle_pci_pt_mmio_failed(&pci_pt_failure,stage,m,e,&io);}
#endif
static struct syle_bus_bsp_piix firmware_piix(uint64_t *g){
 struct syle_bus_bsp_piix _ret{};
 _ret.state=&firmware_vm.devices->state->pci;
 _ret.gpr=g;
 _ret.epoch=&firmware_vm.bsp.firmware_apic.epoch;
 _ret.reference=&firmware_vm.bsp.firmware_apic.reference;
 _ret.quiet=firmware_vm.trace_quiet;
 _ret.sync=clock_sync;
 _ret.read=traced_rd;
 _ret.fetch=io_instruction_fetch;
 _ret.commit=pic_write;
 _ret.trace=log_text;
 _ret.number=log_hex;
 _ret.diagnose=io_instruction_diag;
 return _ret;
}

#endif /* SYLE_HV_RUNTIME_PLATFORM_IRQ_HPP */
