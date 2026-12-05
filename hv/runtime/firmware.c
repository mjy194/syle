#include "../../hvpp/boot/uefi_machine.h"
#include "../../hvpp/hv/host_lane.h"
#include "../../hvpp/vm/runtime_abi.h"
#include "../../hvpp/vm/exit_dispatch.h"
#include "../../hvpp/vm/run.h"
#include "../../hvpp/vm/vcpu/ext/pmu.h"
#include "../../hvpp/vm/vcpu/instructions.h"
#include "../../hvpp/vm/devices/pio_router.h"
#include "../../hvpp/hv/cpu_abi.h"
#include "../../hvpp/vm/devices/pio_adapters.h"
#include "../arch/x86/vmx/io_instruction.h"
#include "../core/firmware_capacity.h"
#ifdef SYLE_HOST_PARALLEL
#include "../../include/syle/host_cpu.h"
#ifdef SYLE_WINDOWS_GUEST
static bool win_restart_host,win_warm_restart;
#endif
#define FMP_HOST_CPUS host_pool.count
#endif
#ifdef SYLE_KERNEL_DEBUG
#include "../../include/syle/host_debug.h"
#endif
/* NONDEFAULT quiet-observer A/B; same timer/exit budgets.
 * Deferred diagnostic bytes are dumped only after guest execution stops. */
/* NONDEFAULT timer IRQ experiment; never a replacement for the frozen cache observer. */
#ifndef SYLE_FIRMWARE_IRQ_FIXTURE
#error "Explicit IRQ fixture required"
#endif
#include "../firmware_timer_irq_session_import.h"
#include "../firmware_timer_irq_delivery.h"
#include "../firmware_irq_window.h"
#include "../firmware_irq_apic.h"
#include "../firmware_irq_cr8.h"
#include "../firmware_irq_cr8_write.h"
#include "../firmware_irq_lvt.h"
#include "../firmware_cpu_mode_de.h"
#include "../firmware_active_cpu_de.h"
#include "../firmware_active_cpu_tsc.h"
#include "../firmware_boot_cpu.h"
#define fcats_query fboot_query
#define fcp_efer_allowed fboot_efer_allowed
#include "../firmware_tsc_read.h"
#include "../firmware_debug_read.h"
#ifndef SYLE_GUEST_VCPU_COUNT
#define SYLE_GUEST_VCPU_COUNT 1
#endif
#ifdef SYLE_RUNTIME_SMP
#include "../../hvpp/vm/guest_control.h"
#define FW_CPU_COUNT firmware_vm.vcpu_count
#elif defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
#define FW_CPU_COUNT firmware_vm.vcpu_count
#else
#define FW_CPU_COUNT SYLE_GUEST_VCPU_COUNT
#endif
#if defined(SYLE_RUNTIME_SMP) && defined(SYLE_HOST_PARALLEL)
#define SYLE_RUNTIME_PARALLEL
#endif
#ifdef SYLE_NESTED_VMX
#include "../arch/x86/vmx/field_plan.h"
#include "../../hvpp/hv/vmx/nested/vmx_nested_context.h"
_Static_assert(SYLE_VMX_NESTED_MAX_FIELDS == LVP_MAX_FIELDS, "nested field plan capacity");
#ifdef SYLE_TRACE_L2_CLOCK
struct nested_timer_counters {
 uint64_t l1_expired,l1_late_ticks,l1_max_late,l1_batched,l1_accept,l1_reflect;
 uint64_t l2_submit,l2_deliver,l1_vmx_expired;
};
static struct nested_timer_counters nested_timer_counters[FW_CPU_CAPACITY];
#endif
#endif
#ifdef SYLE_FIRMWARE_DISK
struct firmware_vm;
static bool disk_tick(struct firmware_vm*);
static bool disk_cs_identity(uint64_t,uint64_t);
#ifdef SYLE_WINDOWS_GUEST
static bool win_irq_active(void);
static uint64_t win_primary_controls(uint64_t planned);
#endif
#else
#define disk_tick(vm) true
#endif
static bool irq_identity(void);
/* NONDEFAULT fixed QEMU/KVM cache experiment. Derived from the frozen
 * read-only observer; no production/default target references this file. */
#ifndef SYLE_CACHE_KVM_FIXTURE
#error "Scoped KVM fixture target required"
#endif
#include "../../hvpp/vm/vcpu/ext/cache.h"
#include "../arch/x86/vmx/retire.h"
#include "../firmware_tpm_transaction.h"
#include "../firmware_vars_rom.h"
#ifdef SYLE_FIRMWARE_CODE_ROM
#include "../firmware_code_rom.h"
#endif
#ifdef SYLE_FIRMWARE_PAUSE
#include "../firmware_pause.h"
#ifdef SYLE_FIRMWARE_HALT
#include "../firmware_halt.h"
static bool halt_supported;
#endif

#endif
#include "../guest_mmio_mov.h"
#include "../firmware_vars_dirty_transaction.h"
#include "../firmware_dirty_cas.h"
#include "../firmware_accessed_cas.h"
#include "../firmware_apic_accessed_transaction.h"
#include "../firmware_apic_svr_dirty_transaction.h"
extern bool fwb_kvm_environment(void);
extern bool fwb_cache_allowed(void);
extern bool fwb_kvm_maintain(void);
#include "../firmware_lint0_quiet.h"
#include "../firmware_platform_id.h"
#include "../firmware_fwcfg_transaction.h"
#include "../../hvpp/vm/devices/firmware_piix_pm.h"
#include "../firmware_preemption_resume.h"
#include "../firmware_cmos.h"
#include "../../hvpp/vm/devices/firmware_cmos_access.h"
#include "../linux_host_clock_hv.h"
#include "../firmware_vcpu_host.h"
#include "../firmware_cpu_mode.h"
#include "../firmware_cpu_profile.h"
#include "../firmware_pci_probe.h"
#include "../../hvpp/vm/devices/pic/masked.h"
#include "../firmware_active_cpu.h"
#include "../firmware_clock_apic_transaction.h"
#include "../diagnostics/clock_cpuid.h"
#include "../linux_vcpu_backend.h"
#include "../../hvpp/hv/vmx/cpu_native.h"
#include "../../include/syle/host_memory.h"
#include "../vmx_memory.h"
#include "../../include/syle/host_log.h"
extern const unsigned char firmware_probe_start[],firmware_probe_end[];
#include "../core/firmware_vm.h"
#include "../../hvpp/boot/firmware_memory_api.h"
#include "../core/firmware_vcpu.h"
#include "../../hvpp/vm/vcpu/state.h"
#include "../../hvpp/vm/vcpu/lapic_handoff.h"
#include "../../hvpp/vm/vcpu/lapic_transfer.h"
static struct firmware_vm firmware_vm;
/* Each executor publishes only to its own stable bank. The coordinator reads
 * after joining it and settling the entry's interrupt/event receipts. */
static enum lvs_result firmware_run_cpu(unsigned id,unsigned owner,struct lvs_state *bank,
 const struct lvs_ops *ops,enum lvs_result (*execute)(void *,struct lvs_state *,const struct lvs_ops *),void *context){
 struct firmware_vcpu_execution *cpu=0;
 if(!id)cpu=&firmware_vm.bsp;
#ifdef SYLE_GUEST_SMP
 else if(id<FW_CPU_COUNT)cpu=&firmware_vm.aps[id-1].execution;
#endif
 if(!cpu||bank!=&cpu->state)return LVS_BAD_STATE;
 cpu->exit=(struct vm_exit_info){0};
 cpu->irq_window_rechecked=false;
 struct vm_cpu_result result=syle_vm_ctx_enter_cpu(firmware_vm.vm_handle,id,owner,bank,ops,execute,context);
 if(result.status==LVS_EXIT)cpu->exit=result.exit;
 return result.status;
}

#include "../core/firmware_host_pool.h"
#include "../../hvpp/hv/host_pool.h"
#define host_pool (*syle_hv_host_pool_checked(sizeof(struct firmware_host_pool), \
    _Alignof(struct firmware_host_pool), SYLE_HOST_POOL_LAYOUT))
static struct fcp_host cpu;
#ifdef SYLE_WINDOWS_GUEST
static struct win_cpu_identity win_identity;
#endif
static struct lhcr_source clock_source;
#ifdef SYLE_WINDOWS_GUEST
static struct win_tsc_binding win_bsp_tsc;
#endif
static uint64_t bsp_secondary_controls(void){
#ifdef SYLE_WINDOWS_GUEST
 if(win_bsp_tsc.sequence)return 0xc2|(1u<<25);
#endif
 return 0xc2;
}
static bool vm_tsc_source_ready(const struct firmware_vm *vm){return vm->tsc.ready&&!vm->tsc.failed&&
 clock_source.sample&&clock_source.properties.verified&&clock_source.properties.invariant&&
 clock_source.properties.hz==10000000&&vm->tsc.cpu==clock_source.properties.cpu&&
 vm->tsc.epoch==clock_source.properties.epoch;}
static bool tsc_source_ready(void){return vm_tsc_source_ready(&firmware_vm);}
#include "../firmware_observer_compact.h"
static struct foc_trace observation_trace;
#ifdef SYLE_RUNTIME_PARALLEL
/* Leave bootstrap space for the three host AP stacks and descriptors.
 * The managed run records a compact boot summary in this buffer. */
static char observation_bytes[1024u*1024u];
#else
static char observation_bytes[2u*1024u*1024u];
#endif
static bool observation_deferred,observation_finished;
static void fmg_emit(uint8_t);
static bool fmg_input(struct firmware_vm *);
/* Original runtime logger has no transmission acknowledgement. This true
 * means callback returned, not a guarantee that every UART byte arrived. */
static bool observation_sink(void*unused,const char*bytes,size_t count){
 (void)unused;char chunk[129];
 for(size_t off=0;off<count;){size_t n=count-off;if(n>128)n=128;
  for(size_t i=0;i<n;i++){chunk[i]=bytes[off+i];}
  chunk[n]=0;log_text(chunk);off+=n;}
 return true;
}
static bool console_sample_quiet;
static void observation_text(const char*s){if(console_sample_quiet)return;if(observation_deferred){size_t n=0;while(s[n])n++;(void)foc_text(&observation_trace,s,n);}else log_text(s);}
static void observation_hex(uint64_t value){if(console_sample_quiet)return;if(observation_deferred)(void)foc_hex(&observation_trace,value);else log_hex(value);}
static bool observation_start(void){
 if(!foc_defer(&observation_trace))return false;
 observation_deferred=true;return true;
}
static bool observation_ok(void){return observation_trace.ready&&!observation_trace.failed&&!observation_finished;}
static void observation_finish(void){
#ifdef SYLE_FIRMWARE_CONSOLE
 extern void log_serial_drain_mode(void);log_serial_drain_mode();
#endif
 if(observation_finished)return;
 observation_finished=true;observation_deferred=false;
 log_text("OVMF.TRACE guest_execution_stopped_deferred_dump_begin\n");
 (void)foc_flush(&observation_trace);
 log_text("OVMF.TRACE dump_end failed=");log_hex(observation_trace.failed);
 log_text(" incomplete=");log_hex(observation_trace.incomplete);
 log_text(" text_calls=");log_hex(observation_trace.text_calls);log_text(" hex_calls=");log_hex(observation_trace.hex_calls);
 log_text(" requested_bytes=");log_hex(observation_trace.requested_bytes);log_text(" accepted_logical_bytes=");log_hex(observation_trace.accepted_bytes);
 log_text(" sink_attempted_bytes=");log_hex(observation_trace.sink_attempted_bytes);log_text(" dropped_bytes=");log_hex(observation_trace.dropped_bytes);
 log_text(" encoded_bytes=");log_hex(observation_trace.encoded_bytes);
 log_text(" dictionary_entries=");log_hex(observation_trace.dict_count);
 log_text(" decoded_events=");log_hex(observation_trace.decoded_events);log_text(" decoded_bytes=");log_hex(observation_trace.decoded_bytes);
 log_text(" compact_v1_selected_records_only_same30s_sameVMslice_no_new_clock_sample\n");
}
static void observation_fatal(void){observation_deferred=false;log_text("OVMF.TRACE unsafe_host_fatal_no_drain_guarantee\n");}
#ifdef SYLE_FIRMWARE_CONSOLE
#include "../../hvpp/vm/devices/pci_serial.h"
#if defined(SYLE_FIRMWARE_CONSOLE_PROBE) || defined(SYLE_FIRMWARE_DISK_PROBE)
/* Only legacy probe matching consumes captured output. */
static uint8_t console_output[65536];static unsigned console_count;
#endif
static void console_live_byte(uint8_t b){
#if defined(SYLE_FIRMWARE_CONSOLE_PROBE) || defined(SYLE_FIRMWARE_DISK_PROBE)
 if(console_count==sizeof console_output)console_count=0;
 console_output[console_count++]=b;
#endif
 fmg_emit(b);
}
#endif
#ifdef SYLE_WINDOWS_GUEST
#ifdef SYLE_GUEST_SMP
static const char bsp_clock_readback[]="clock_readback";
#endif
static bool win_user_cpuid_seen,win_user_pause_seen,win_step_read_seen;
static void win_first_exit(bool *seen,const char *event,uint64_t rip){
 if(*seen)return;
 *seen=true;
 log_text(event);log_hex(rip);log_text("\n");
}
#endif
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL) && defined(SYLE_FIRMWARE_PERSISTENT)
#define SYLE_BOOT_PERF
static uint64_t fmp_tsc(void);
static void perf_irq_event(const char *event,unsigned vector,unsigned source,uint64_t rip);
static void perf_priority(const char *event,unsigned before,unsigned after,uint64_t rip);
static void perf_hlt(uint64_t rip,uint64_t flags);
static void perf_wake(unsigned vector);
static void perf_queue(const char *event,unsigned vector,unsigned source);
static void perf_mark(const char *stage);
static void perf_early_mark(const char *stage);
static const char *bsp_branch;
static uint64_t bsp_nested_runs;
#define BSP_BRANCH(name) (bsp_branch=(name))
#else
#define perf_irq_event(...) ((void)0)
#define perf_priority(...) ((void)0)
#define perf_hlt(...) ((void)0)
#define perf_wake(...) ((void)0)
#define perf_queue(...) ((void)0)
#define perf_mark(stage) ((void)0)
#define perf_early_mark(stage) ((void)0)
#define BSP_BRANCH(name) ((void)0)
#endif
#define log_text observation_text
#define log_hex observation_hex
#ifdef SYLE_FAST_REFERENCE
#include "../../hvpp/boot/host_reference_clock.h"
extern bool lvn_read_reference_tsc_page_msr(uint64_t*);
extern bool lvn_write_reference_tsc_page_msr(uint64_t);
extern bool linux_host_clock_native_tsc_scale(uint64_t *scale_out);
static void *m2_hv_ref_map(uint64_t page){return paging_phys_to_virt(page);}
static bool m2_hv_ref_release(uint64_t page){return pmm_free_page(page)!=0;}
static const struct firmware_reference_clock_ops reference_ops={
 .allocate=pmm_alloc_page,.map=m2_hv_ref_map,.write=lvn_write_reference_tsc_page_msr,
 .release=m2_hv_ref_release,.read=syle_hv_ref_read
};
#if defined(SYLE_L2_TSC_SCALING) || defined(SYLE_RUNTIME_SMP) || defined(SYLE_WINDOWS_GUEST)
static bool m2_hv_ref_sequence_valid(uint32_t sequence){
 return syle_hv_ref_sequence_valid(&host_pool.reference_clock,sequence);
}
#endif
static bool m2_hv_ref_start(struct lhcr_source *source,uint64_t last){
 return syle_hv_ref_start(&host_pool.reference_clock,source,last,&reference_ops,
                          lvn_read_reference_tsc_page_msr,linux_host_clock_native_tsc_scale);
}
static bool m2_hv_ref_stop(struct lhcr_source *source){
 return syle_hv_ref_stop(&host_pool.reference_clock,source,&reference_ops);
}
#endif
static bool clock_init(struct firmware_vm *vm) {
 struct lhc_sample sample;
 if(!linux_host_clock_native_source(&clock_source)||clock_source.properties.hz!=10000000||
 !clock_source.properties.verified||!clock_source.properties.invariant||!clock_source.sample||
 !clock_source.sample(clock_source.ctx,&sample)||sample.cpu!=clock_source.properties.cpu||
 sample.epoch!=clock_source.properties.epoch)return false;
#ifdef SYLE_FAST_REFERENCE
#if !defined(SYLE_NESTED_VMX_TIMER) && !defined(SYLE_WINDOWS_GUEST)
 if(FW_CPU_COUNT>8)
#endif
 if(!m2_hv_ref_start(&clock_source,sample.tsc))return false;
#endif
 if(!ft100_mmio_init(&vm->bsp.firmware_apic.clock,sample.epoch,sample.tsc,clock_source.max_gap))return false;
 vm->bsp.firmware_apic.epoch=sample.epoch;vm->bsp.firmware_apic.reference=sample.tsc;
 return true;
}
static bool vm_clock_sync(struct firmware_vm *vm) {
 struct lhc_sample sample={0};
 struct ft100 before=vm->bsp.firmware_apic.clock.timer;
 const char*cause="already_failed";bool sampled=false;
 enum ft100_result timer_result=FT100_BAD;bool timer_called=false,pm_called=false;
 if(vm->bsp.firmware_apic.failed)goto stop;
 cause="source_missing";if(!clock_source.sample)goto stop;
 cause="source_sample_failed";if(!clock_source.sample(clock_source.ctx,&sample))goto stop;
 sampled=true;cause="source_cpu_mismatch";if(sample.cpu!=clock_source.properties.cpu)goto stop;
 cause="source_epoch_mismatch";if(sample.epoch!=clock_source.properties.epoch)goto stop;
 cause="virtual_tsc_source_failed";
 if(!vm_tsc_source_ready(vm)||!ftsc_sample(&vm->tsc,host_pool.bsp.host.vmcs.page,sample.epoch,sample.cpu,sample.tsc))goto stop;
 vm->bsp.firmware_apic.epoch=sample.epoch;vm->bsp.firmware_apic.reference=sample.tsc;
 if(vm->bsp.irq_session.ready){
  cause="irq_route_failed";
  /* Once Windows owns the LAPIC, the masked firmware timer can
   * advance its reference without inspecting the active VMCS. */
  bool verify_owner=true;
#ifdef SYLE_WINDOWS_GUEST
  verify_owner=!vm->interrupts.active||!vm->bsp.irq_session.owner.masked||vm->bsp.irq_session.owner.pending||
               vm->bsp.irq_session.owner.in_service||vm->bsp.irq_session.owner.reserved||vm->bsp.irq_session.active_attempt;
#endif
  if((verify_owner&&!irq_identity())||!ftirt_sample(&vm->bsp.irq_route,sample.tsc,0,0))goto stop;
 }else if(vm->bsp.firmware_apic.clock.timer.lvt==0x20020&&vm->bsp.firmware_apic.clock.timer.initial==10000000&&
          vm->bsp.firmware_apic.clock.timer.divisor==1&&vm->bsp.firmware_apic.clock.timer.armed){
  cause="irq_transfer_failed";
  if(!irq_identity()||!ftis_import(&vm->bsp.irq_session,&vm->bsp.irq_route,&vm->bsp.firmware_apic.clock.timer,
      host_pool.bsp.host.vmcs.page,host_pool.bsp.host.vmcs.page,sample.epoch,sample.tsc,true))goto stop;
  if(!observation_start())goto stop;
  log_text("OVMF.IRQ old_timer_retired pending=");log_hex(vm->bsp.irq_session.owner.pending);
  log_text(" deadline=");log_hex(vm->bsp.irq_session.owner.deadline_bus);log_text("\n");
 }else {
 timer_called=true;timer_result=ft100_sample(&vm->bsp.firmware_apic.clock.timer,sample.epoch,sample.tsc,0);
 cause=timer_result==FT100_STOP?"timer_unmasked_due":"timer_clock_or_shape_failed";
 if(timer_result!=FT100_OK)goto stop;
 }
 cause="pm_clock_or_shape_failed";
 if(vm->devices.state->pci.pm.ready){pm_called=true;if(!fpm_sample(&vm->devices.state->pci.pm,sample.epoch,sample.tsc))goto stop;}
 return true;
stop:
 observation_finish();
 vm->bsp.firmware_apic.failed=true;if(vm->bsp.irq_session.ready){vm->bsp.irq_session.failed=true;fti_quarantine(&vm->bsp.irq_session.owner);}else vm->bsp.firmware_apic.clock.timer.terminal=true;
 log_text("OVMF.CLOCK_APIC stop_cause=");log_text(cause);
 log_text(" sampled=");log_hex(sampled);log_text(" sample_cpu=");log_hex(sample.cpu);
 log_text(" expected_cpu=");log_hex(clock_source.properties.cpu);
 log_text(" sample_epoch=");log_hex(sample.epoch);log_text(" expected_epoch=");log_hex(clock_source.properties.epoch);
 log_text(" sample_reference=");log_hex(sample.tsc);log_text(" source_maxgap=");log_hex(clock_source.max_gap);
 log_text(" timer_called=");log_hex(timer_called);log_text(" timer_result=");log_hex(timer_result);
 log_text(" pm_called=");log_hex(pm_called);log_text("\n");
 log_text("OVMF.CLOCK_APIC stop_timer_before epoch=");log_hex(before.epoch);
 log_text(" origin=");log_hex(before.origin);log_text(" last=");log_hex(before.last);
 log_text(" deadline_bus=");log_hex(before.deadline_bus);log_text(" period_bus=");log_hex(before.period_bus);
 log_text(" maxgap=");log_hex(before.max_gap);log_text(" initial=");log_hex(before.initial);
 log_text(" divisor=");log_hex(before.divisor);log_text(" lvt=");log_hex(before.lvt);
 log_text(" ready=");log_hex(before.ready);log_text(" armed=");log_hex(before.armed);log_text(" terminal=");log_hex(before.terminal);log_text("\n");
 log_text("OVMF.CLOCK_APIC stop_pm ready=");log_hex(vm->devices.state->pci.pm.ready);log_text(" failed=");log_hex(vm->devices.state->pci.pm.failed);
 log_text(" epoch=");log_hex(vm->devices.state->pci.pm.epoch);log_text(" origin=");log_hex(vm->devices.state->pci.pm.origin);
 log_text(" last=");log_hex(vm->devices.state->pci.pm.last);log_text(" maxgap=");log_hex(vm->devices.state->pci.pm.max_gap);log_text(" ticks=");log_hex(vm->devices.state->pci.pm.ticks);
 log_text(" status=");log_hex(vm->devices.state->pci.pm.timer_status);log_text("\n");
 log_text("OVMF.CLOCK_APIC clock_or_expiry_stop, event retained\n");return false;
}
static bool clock_sync(void){return vm_clock_sync(&firmware_vm);}
static bool cpu_init(void){
 host_clock_cpuid_diag();
 uint32_t a,b,c,d;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0),"c"(0));cpu.max_basic=a;
 if(a<1||b!=0x756e6547||c!=0x6c65746e||d!=0x49656e69)return false;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000000u),"c"(0));cpu.max_extended=a;
 if(a<0x80000008u)return false;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1),"c"(0));cpu.basic_edx=d;
#ifdef SYLE_WINDOWS_GUEST
 win_identity.signature=a;
 cpu.basic_ecx=c;cpu.clflush_units=(b>>8)&255;
 for(unsigned i=0;i<3;i++){
  struct fcp_result *brand=&win_identity.brand[i];
  __asm__ volatile("cpuid":"=a"(brand->a),"=b"(brand->b),"=c"(brand->c),"=d"(brand->d)
                   :"a"(0x80000002u+i),"c"(0));
 }
#endif
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000001u),"c"(0));cpu.extended_edx=d;
#ifdef SYLE_WINDOWS_GUEST
 cpu.extended_ecx=c;
#endif
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000008u),"c"(0));cpu.physical_bits=a&255;cpu.virtual_bits=(a>>8)&255;
 return fcats_supported(&cpu);
}
static _Alignas(16) unsigned char fallback_stack[4096];
extern const unsigned char firmware_vars_start[],firmware_vars_end[];
static __attribute__((noreturn)) void fatal(void){observation_fatal();panic("OVMF.CLOCK_APIC unsafe host/ownership");}
static __attribute__((noreturn)) void fallback(void){fatal();}
static uint64_t alloc(void*x){(void)x;return pmm_alloc_page();}
static bool release(void*x,uint64_t p){(void)x;return pmm_free_page(p)!=0;}
static void*map(void*x,uint64_t p){(void)x;return paging_phys_to_virt(p);}
static struct vmx_memory_snapshot wb_snapshot;
static bool wb_snapshot_ready;
static bool wb(void*x,uint64_t p){
 (void)x;
 if(!paging_page_rw_wb(p))return false;
 if(!wb_snapshot_ready){
  if(!vmx_memory_capture_snapshot(&wb_snapshot))return false;
  wb_snapshot_ready=true;
 }
 return vmx_memory_snapshot_region_wb(&wb_snapshot,p);
}
static const struct sg_memory_ops memory_ops={0,alloc,release,map,wb};
#ifdef SYLE_WINDOWS_RAM_4G
static bool prepare_wb(void *snapshot,uint64_t physical){
 return paging_page_rw_wb(physical)&&vmx_memory_snapshot_region_wb(snapshot,physical);
}
#endif
static bool prepare_firmware_memory(struct firmware_vm *vm,unsigned bits){
 struct sg_memory_ops owner=memory_ops;
#ifdef SYLE_WINDOWS_RAM_4G
 /* No guest or AP owner is running during synchronous allocation. Each
  * page still receives its own page-table and MTRR range checks. */
 static struct vmx_memory_snapshot snapshot;
 if(!vmx_memory_capture_snapshot(&snapshot))return false;
 owner.context=&snapshot;owner.writeback=prepare_wb;
#endif
 bool ok=fwm_cpp_prepare(&vm->memory,&owner,firmware_probe_start,(size_t)(firmware_probe_end-firmware_probe_start),
                     firmware_vars_start,(size_t)(firmware_vars_end-firmware_vars_start),bits);
#ifdef SYLE_WINDOWS_RAM_4G
 if(vm->memory.owner.context==&snapshot&&vm->memory.owner.writeback==prepare_wb)vm->memory.owner=memory_ops;
#endif
 if(ok){
  vm->paging_policy=fmm_profile_policy(false);
  vm->startup_paging_policy=fmm_profile_policy(true);
  vm->memory.paging_policy=&vm->paging_policy;
  vm->memory.startup_paging_policy=&vm->startup_paging_policy;
 }
 return ok;
}
#ifdef SYLE_HOST_PARALLEL
static bool fmp_call(unsigned,enum fmp_operation,uint64_t,uint64_t);
static bool fmp_read(uint32_t,uint64_t *);
static bool fmp_write(uint32_t,uint64_t);
static bool fmp_quiescent(void);
static bool fmp_switch(uint64_t,uint64_t);
static bool fmp_shared_invept(void);
static unsigned fmp_owner(unsigned);
#ifdef SYLE_NESTED_VMX
struct nested_vmcs_batch;
static bool fmp_vmcs_batch(struct nested_vmcs_batch *,bool);
static enum lvs_result fmp_nested_run(struct nested_l1_context *,bool);
static bool fmp_nested_invept(unsigned,uint64_t);
#endif
static enum lvs_result fmp_run_remote(void);
#define FW_SWITCH(from,to) fmp_switch(from,to)
#define FW_SHARED_INVEPT() fwm_cpp_synchronize(&firmware_vm.memory)
#define FW_AP_RUN() fmp_run_remote()
#define FW_QUIESCENT() fmp_quiescent()
#else
#define FW_SWITCH(from,to) lvb_switch_current(&host_pool.bsp.backend,from,to)
#define FW_SHARED_INVEPT() fwm_cpp_synchronize(&firmware_vm.memory)
#define FW_AP_RUN() firmware_run_cpu(firmware_vm.selected_ap,0,&firmware_ap.execution.state,&firmware_ap.execution.state_ops,0,0)
#define FW_QUIESCENT() (!paging_ap_start_attempted())
#endif
static uint32_t fmg_selected_lane(void){
#ifdef SYLE_HOST_PARALLEL
 return fmp_owner(host_pool.selected);
#else
 return 0;
#endif
}
static bool fmg_lane_read(void *context,uint32_t lane,uint32_t field,uint64_t *value){
 if(context!=&host_pool||lane!=fmg_selected_lane())return false;
#ifdef SYLE_HOST_PARALLEL
 return fmp_read(field,value);
#else
 return lvb_read(&host_pool.bsp.backend,field,value);
#endif
}
static bool fmg_lane_write(void *context,uint32_t lane,uint32_t field,uint64_t value){
 if(context!=&host_pool||lane!=fmg_selected_lane())return false;
#ifdef SYLE_HOST_PARALLEL
 return fmp_write(field,value);
#else
 return host_pool.bsp.ops.vmwrite(host_pool.bsp.ops.context,field,value);
#endif
}
static bool rd(uint32_t f,uint64_t*v){return syle_hv_read_lane(fmg_selected_lane(),f,v);}
static bool traced_rd(uint32_t f,uint64_t*v){
 if(rd(f,v))return true;
 observation_finish();
 log_text("OVMF.CLOCK_APIC vmread_failed field=");log_hex(f);log_text("\n");return false;
}
static bool wr(uint32_t f,uint64_t v){return syle_hv_write_lane(fmg_selected_lane(),f,v);}
static bool pic_write(void*x,uint32_t f,uint64_t v){(void)x;return wr(f,v);}
static bool fmg_commit_rip(void*x,uint64_t next_rip){(void)x;return wr(0x681e,next_rip);}
static bool safe(void){uint64_t a,b,c;__asm__ volatile("mov %%cr0,%0":"=r"(a));__asm__ volatile("mov %%cr3,%0":"=r"(b));__asm__ volatile("mov %%cr4,%0":"=r"(c));return syle_hv_host_pool_control_intact(firmware_vm.bsp.state.host_dirty,a,b,c);}
static bool irq_write(void*ctx,uint32_t field,uint64_t value){
 (void)ctx;uint64_t readback;
 return wr(field,value)&&rd(field,&readback)&&readback==value;
}
static bool irq_planned(uint32_t encoding,uint64_t*out){
 return syle_hv_host_pool_planned_field(encoding,out);
}
/* Keep MOV DR exiting enabled. Its exit takes priority over the DR4/5 #UD,
 * so the dispatcher must validate the encoding even when VMX delivers #DB. */
#if defined(SYLE_KERNEL_DEBUG) && defined(SYLE_WINDOWS_GUEST)
#define SYLE_DEBUG_L1_PF
static bool debug_pf_read(void *ctx,uint32_t field,uint64_t *value){
 (void)ctx;return rd(field,value);
}
static bool debug_pf_control(struct firmware_vcpu_execution *vcpu){
 bool wanted=host_debug_pf_armed() && win_irq_active();
 return vcpu_debug_pf_configure(&vcpu->debug_pf,wanted,0,debug_pf_read,pic_write);
}
static bool debug_pf_exit(unsigned,struct firmware_vcpu_execution*,uint64_t);
#endif
static bool de_gate(struct fcmd_gate*g){
 uint64_t bitmap,required=0x42;
#ifdef SYLE_WINDOWS_GUEST
 if(win_irq_active())required=0x40;
#endif
 *g=(struct fcmd_gate){.host_leaf1_edx=cpu.basic_edx,
 .cr4_fixed0=host_pool.bsp.host.caps.cr4_fixed0,.cr4_fixed1=host_pool.bsp.host.caps.cr4_fixed1};
 return (cpu.basic_edx&4)&&
 rd(0x4002,&g->primary_controls)&&(g->primary_controls&(UINT64_C(1)<<23))&&
 rd(0x2802,&g->debugctl)&&!g->debugctl&&rd(0x681a,&g->dr7)&&g->dr7==0x400&&
 rd(0x6822,&g->pending_debug)&&!g->pending_debug&&
 rd(0x4012,&g->entry_controls)&&(g->entry_controls&4)&&
 rd(0x400c,&g->exit_controls)&&(g->exit_controls&4)&&
 rd(0x4004,&bitmap)&&(bitmap&0x42)==required&&(host_pool.bsp.host.caps.cr4_fixed1&8)&&
 g->primary_controls<=UINT32_MAX&&g->entry_controls<=UINT32_MAX&&g->exit_controls<=UINT32_MAX&&bitmap<=UINT32_MAX&&(!firmware_vm.bsp.legacy_pic.active||bitmap==(required
#ifdef SYLE_DEBUG_L1_PF
 |(firmware_vm.bsp.debug_pf.armed?0x4000u:0u)
#endif
 ));
}
static bool de_mode_write(const struct cpu_control_state *current,enum fcm_register reg,uint64_t value,struct cpu_control_state*out){
 struct fcmd_gate gate;
 struct cpu_control_state base=*current;
#ifdef SYLE_WINDOWS_GUEST
 if(reg==FCM_CR4&&(value&FCM_EXTRA&~(uint64_t)firmware_vm.bsp.native.extra_cr4))return false;
#endif
#ifdef SYLE_NESTED_VMX
 uint64_t vmxe=(reg==FCM_CR4?value:base.cr4)&0x2000;
 if(vmxe&&!firmware_vm.nested_enabled)return false;
 if(!vmxe&&firmware_vm.nested_current->vmcs.root)return false;
 base.cr4&=~UINT64_C(0x2000);
 if(reg==FCM_CR4)value&=~UINT64_C(0x2000);
#endif
 if(!de_gate(&gate)||!fcmd_write(&base,firmware_vm.memory.layout.ram.size,reg,value,&gate,out))return false;
#ifdef SYLE_NESTED_VMX
 out->cr4|=vmxe;
#endif
 return true;
}
static bool irq_identity(void){
 struct fcmd_gate gate;if(!de_gate(&gate))return false;
 uint64_t current=UINT64_MAX,secondary,eptp,pin,cr4,flags,expected_primary,expected_pin,expected_entry,efer,cs,cs_ar;unsigned char bad;
 __asm__ volatile("pushfq;pop %0":"=r"(flags));
 __asm__ volatile("vmptrst %1;setna %0":"=qm"(bad),"=m"(current)::"cc","memory");
 if(!irq_planned(0x4002,&expected_primary))return false;
#ifdef SYLE_WINDOWS_GUEST
 expected_primary=win_primary_controls(expected_primary);
#endif
 return irq_planned(0x4000,&expected_pin)&&
 irq_planned(0x4012,&expected_entry)&&!(expected_primary&4)&&
 !bad&&current==host_pool.bsp.host.vmcs.page&&host_pool.bsp.host.ready&&!host_pool.bsp.host.quarantined&&safe()&&
 !(flags&0x200)&&!lvn_armed_rip&&FW_QUIESCENT()&&
 gate.primary_controls==(expected_primary|((firmware_vm.bsp.irq_window.armed||firmware_vm.bsp.legacy_pic.window)?4:0))&&(gate.primary_controls&(1u<<31))&&
 rd(0x401e,&secondary)&&secondary==bsp_secondary_controls()&&rd(0x201a,&eptp)&&eptp==firmware_vm.memory.eptp&&
 rd(0x4000,&pin)&&pin==expected_pin&&!(pin&0x80)&&fag_host_events_exit(pin)&&
 gate.entry_controls==(expected_entry|0x200)&&!(gate.entry_controls&~UINT64_C(0xd3ff))&&
 rd(0x2806,&efer)&&
#ifdef SYLE_WINDOWS_GUEST
 (efer&~UINT64_C(0x801))==0x500&&
#else
 (efer&~UINT64_C(1))==0x500&&
#endif
 rd(0x0802,&cs)&&cs&&cs<=UINT16_MAX&&
 rd(0x4816,&cs_ar)&&
#ifdef SYLE_FIRMWARE_DISK
 disk_cs_identity(cs,cs_ar)
#else
 !(cs&7)&&(cs_ar&~UINT64_C(1))==0xa09a
#endif
&&rd(0x6804,&cr4)&&!(cr4&~(UINT64_C(0x26f8)|FCM_PCE|FCM_EXTRA));
}
static bool irq_snapshot(struct lei_snapshot*out,uint32_t*primary){
 uint64_t flags,block,activity,event,vector=0,debug,dr7,p;
 if(!irq_identity()||!rd(0x6820,&flags)||!rd(0x4824,&block)||!rd(0x4826,&activity)||
 !rd(0x4016,&event)||!rd(0x6822,&debug)||!rd(0x681a,&dr7)||!rd(0x4002,&p)||
 (firmware_vm.bsp.native.resume&&!rd(0x4408,&vector))||debug||dr7!=0x400||!(flags&2)||(flags&~UINT64_C(0x250ed7))||(flags&0x100)||
 (vector&0x80000000)||block>2||activity>1||event||p>UINT32_MAX)return false;
 *out=(struct lei_snapshot){.rflags=flags,.blocking=(uint32_t)block,.activity=(uint32_t)activity};
 *primary=(uint32_t)p;
if(!firmware_vm.trace_quiet || firmware_vm.bsp.irq_session.owner.pending || firmware_vm.bsp.irq_session.owner.in_service){
 log_text("OVMF.IRQ fresh_gate flags=");log_hex(flags);log_text(" blocking=");log_hex(block);
 log_text(" activity=");log_hex(activity);log_text(" vectoring_raw=");log_hex(vector);log_text("\n");
 }
 return true;
}
static bool cache_sample(void*ctx){(void)ctx;return safe()&&clock_sync();}
/* Fixed single stopped-vCPU fixture. Current VMCS, not just the planner,
 * must bind the owned EPT and disable VPID before guest-page-table mutation.
 * VM entry then invalidates VPID0 linear/combined translations. */
static bool dirty_admit(void){
 uint64_t secondary,eptp,primary,flags;
 __asm__ volatile("pushfq;pop %0":"=r"(flags));
 return safe()&&!(flags&0x200)&&!lvn_armed_rip&&FW_QUIESCENT()&&
  traced_rd(0x4002,&primary)&&(primary&(UINT64_C(1)<<31))&&
  traced_rd(0x401e,&secondary)&&secondary==bsp_secondary_controls()&&
  traced_rd(0x201a,&eptp)&&eptp==firmware_vm.memory.eptp&&(eptp&4095)==0x1e;
}
static enum fwd_cas_result dirty_cas(void*ctx,uint64_t*p,uint64_t old,uint64_t value){
 (void)ctx;return fwd_atomic_cas(p,old,value);
}
static enum fwd_cas_result accessed_cas(void*ctx,uint64_t*p,uint64_t old,uint64_t value){
 (void)ctx;return faa_atomic_cas(p,old,value);
}
static bool reg_read(unsigned,uint64_t*);
static void io_instruction_diag(uint64_t rip);
/* Read-only rejection evidence. Never authorizes retry/resume or touches A/D. */
static void apic_id_diagnose(const struct fmm_memory*m,const struct fat_exit*e){
 static const unsigned mapregs[16]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 uint64_t regs[16];for(unsigned i=0;i<16;i++)regs[i]=i==4?e->rsp:firmware_vm.bsp.native.gpr[mapregs[i]];
 uint8_t bytes[15];size_t n=fmm_fetch(m,e->rip,bytes);struct guest_mmio_mov mov;
 bool decoded=n&&guest_mmio_mov_decode(bytes,n,e->rip,regs,&mov);
 io_instruction_diag(e->rip);
 log_text("OVMF.CACHE_KVM APIC_ID_diag decoded=");log_hex(decoded);
 if(decoded){log_text(" decoded_linear=");log_hex(mov.linear);log_text(" next_rip=");log_hex(mov.next_rip);}
 log_text(" observed_gla=");log_hex(e->linear);log_text(" observed_gpa=");log_hex(e->physical);
 log_text(" cr0=");log_hex(m->cr0);log_text(" cr3=");log_hex(m->cr3);log_text(" cr4=");log_hex(m->cr4);
 log_text(" efer=");log_hex(m->efer);log_text(" advanced=");log_hex(m->advanced_ept_info);log_text("\n");
 struct fmm_vars_diagnostic d;
 /* Reuse the owned generic walk half only; VARS backing fields are inapplicable. */
 if(fmm_diagnose_vars_write(m,e->linear,e->physical,&d)){
  log_text("OVMF.CACHE_KVM APIC_ID_walk mode=");log_hex(d.mode_ok);log_text(" canonical=");log_hex(d.canonical);
  log_text(" read_ok=");log_hex(d.read_ok);log_text(" read_gpa=");log_hex(d.read_gpa);
  log_text(" attrs=");log_hex(d.read_attributes);
  log_text(" write_ok=");log_hex(d.write_ok);log_text(" write_gpa=");log_hex(d.write_gpa);
  log_text(" write_attrs=");log_hex(d.write_attributes);log_text(" stop=");log_hex(d.stop);log_text("\n");
  for(unsigned i=0;i<d.count;i++){
   log_text("OVMF.CACHE_KVM APIC_ID_PTE level=");log_hex(i);log_text(" entry_gpa=");log_hex(d.entries[i].entry_gpa);
   log_text(" value=");log_hex(d.entries[i].value);log_text("\n");
  }
 }
}
/* Read-only evidence on the stopped-vCPU. No A/D, timer or device update. */
static void irq_lvt_diagnose(const struct fmm_memory*m,const struct fat_exit*e){
 static const unsigned rm[16]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 uint64_t regs[16];for(unsigned i=0;i<16;i++)regs[i]=i==4?e->rsp:firmware_vm.bsp.native.gpr[rm[i]];
 uint8_t bytes[15];size_t n=fmm_fetch(m,e->rip,bytes);struct guest_mmio_mov plan;
 bool decoded=n&&guest_mmio_mov_decode(bytes,n,e->rip,regs,&plan);
 io_instruction_diag(e->rip);
 log_text("OVMF.IRQ LVT_same_diag decoded=");log_hex(decoded);
 if(decoded){log_text(" width=");log_hex(plan.width);log_text(" write=");log_hex(plan.write);
 log_text(" reg=");log_hex(plan.reg);log_text(" value=");log_hex(plan.store_value);
 log_text(" linear=");log_hex(plan.linear);log_text(" next_rip=");log_hex(plan.next_rip);}
 log_text(" observed_gla=");log_hex(e->linear);log_text(" observed_gpa=");log_hex(e->physical);
 log_text(" flags=");log_hex(e->rflags);log_text(" blocking=");log_hex(e->blocking);
 log_text(" debug=");log_hex(e->pending_debug);log_text(" entry=");log_hex(e->entry_event);log_text("\n");
 for(unsigned i=0;i<16;i++){log_text("OVMF.IRQ LVT_gpr index=");log_hex(i);log_text(" value=");log_hex(regs[i]);}
 log_text("OVMF.IRQ LVT_live fixed_value20020 last=");log_hex(firmware_vm.bsp.irq_session.owner.last);
 log_text(" origin=");log_hex(firmware_vm.bsp.irq_session.owner.origin);log_text(" deadline=");log_hex(firmware_vm.bsp.irq_session.owner.deadline_bus);
 log_text(" period=");log_hex(FTI_PERIOD_BUS);log_text(" expirations=");log_hex(firmware_vm.bsp.irq_session.owner.expirations);
 log_text(" pending=");log_hex(firmware_vm.bsp.irq_session.owner.pending);log_text(" ISR=");log_hex(firmware_vm.bsp.irq_session.owner.in_service);
 log_text(" reserved=");log_hex(firmware_vm.bsp.irq_session.owner.reserved);log_text(" active_attempt=");log_hex(firmware_vm.bsp.irq_session.active_attempt);
 log_text(" terminal=");log_hex(firmware_vm.bsp.irq_session.owner.terminal);log_text(" source_epoch=");log_hex(firmware_vm.bsp.firmware_apic.epoch);log_text("\n");
 struct fmm_vars_diagnostic d;
 if(fmm_diagnose_vars_write(m,e->linear,e->physical,&d)){
  log_text("OVMF.IRQ LVT_walk mode=");log_hex(d.mode_ok);log_text(" read_ok=");log_hex(d.read_ok);
  log_text(" write_ok=");log_hex(d.write_ok);log_text(" write_gpa=");log_hex(d.write_gpa);
  log_text(" write_attrs=");log_hex(d.write_attributes);log_text(" stop=");log_hex(d.stop);log_text(" VARS_backing_inapplicable\n");
  for(unsigned i=0;i<d.count;i++){log_text("OVMF.IRQ LVT_PTE gpa=");log_hex(d.entries[i].entry_gpa);log_text(" value=");log_hex(d.entries[i].value);}
 }
}
static bool cache_read(void *unused,uint32_t field,uint64_t *value){(void)unused;return rd(field,value);}
#ifdef SYLE_WINDOWS_GUEST
/* Legacy profile-selected ordering-only policy. This does not flush caches
 * or establish coherency for assigned DMA devices; an explicit VM/host cache
 * domain contract is still required to replace the profile assumption. */
static bool guest_cache_barrier(void*ctx){
 (void)ctx;
 __asm__ volatile("mfence":::"memory");
 return true;
}
struct cache_retirement_context {struct fwb_state *state;struct vmx_retirement retirement;uint64_t next;};
static bool cache_retire_rip(void *ctx){
 const struct cache_retirement_context *c=ctx;
 return vmx_retire(c->retirement.flags,c->retirement.blocking,c->next,
                   &c->state->failed,&c->state->busy,0,pic_write);
}
#endif
static bool cache_maintain(void*ctx){
 bool *attempted=ctx;
 if(!attempted)return false;
 if(*attempted||!safe()||lvn_armed_rip||!fwb_cache_allowed())return false;
 *attempted=true; /* Irreversible operation may start; never retry. */
 log_text("OVMF.CACHE_KVM attempting_L1_WBINVD outer_KVM_owns_physical_effect\n");
 bool maintained=fwb_kvm_maintain();
 log_text("OVMF.CACHE_KVM maintenance_returned=");log_hex(maintained);log_text("\n");
 return maintained&&safe();
}
static bool enable(void){
 uint64_t f,lo,hi,v,c0,c4;__asm__ volatile("pushfq;pop %0":"=r"(f));
 /* Normalize UEFI-inherited BSP CR0/CR4 before capturing host_pool.bsp.control.cr0/host_pool.bsp.control.cr4
  * so bare-metal firmware settings (CR0.NE=0, CR4.OSXSAVE/PKE/CET=1) match VMX host rules. */
 __asm__ volatile("mov %%cr0,%0":"=r"(c0));
 __asm__ volatile("mov %%cr4,%0":"=r"(c4));
 c0=(c0&~UINT64_C(0xc))|UINT64_C(0x20);
 c4=(c4&~((UINT64_C(1)<<18)|(UINT64_C(1)<<22)|(UINT64_C(1)<<23)))|UINT64_C(0x600);
 __asm__ volatile("mov %0,%%cr0;mov %1,%%cr4"::"r"(c0),"r"(c4):"memory");
 __asm__ volatile("mov %%cr0,%0":"=r"(host_pool.bsp.control.cr0));__asm__ volatile("mov %%cr3,%0":"=r"(host_pool.bsp.control.cr3));__asm__ volatile("mov %%cr4,%0":"=r"(host_pool.bsp.control.cr4));
 if((f&0x600)||(host_pool.bsp.control.cr4&0x2000)||!FW_QUIESCENT())return false;
 if(!lvn_read_msr(&firmware_vm.bsp.native,0x3a,&v)||(v&5)!=5||!lvn_read_msr(&firmware_vm.bsp.native,0x488,&lo)||!lvn_read_msr(&firmware_vm.bsp.native,0x489,&hi))return false;
 v=host_pool.bsp.control.cr4|0x2000;if((v&lo)!=lo||(v&~hi))return false;
 __asm__ volatile("mov %0,%%cr4"::"r"(v):"memory");host_pool.bsp.control.vmxe_changed=true;return true;
}
static bool close_bsp_cpu(void){
 if(host_pool.bsp.backend.bound&&!lvb_is_owner(&host_pool.bsp.backend))return false;
 if(host_pool.bsp.control.vmxe_changed&&!safe())return false;
 if(!lvh_close(&host_pool.bsp.host))return false;
 if(host_pool.bsp.control.vmxe_changed){
  uint64_t restored;
  __asm__ volatile("mov %1,%%cr4;mov %%cr4,%0":"=r"(restored):"r"(host_pool.bsp.control.cr4):"memory");
  if(restored!=host_pool.bsp.control.cr4)return false;
  host_pool.bsp.control.vmxe_changed=false;
 }
 return firmware_cpu_reset_closed(&host_pool.bsp);
}
static bool cpu_state_read(void*c,uint32_t f,uint64_t*v){(void)c;return rd(f,v);}
static bool cpu_state_write(void*c,uint32_t f,uint64_t v){(void)c;return wr(f,v);}
/* Only the owning VMCS may supply this logical CPU's architectural image.
 * Nested L2 uses another VMCS and cannot consume queued L1 state changes. */
static uint64_t cpu_state_identity(void *context){
 const uint64_t expected=*(const uint64_t*)context;
 if(!expected)return 0;
 uint64_t current;unsigned char bad;
 __asm__ volatile("vmptrst %1;setna %0":"=qm"(bad),"=m"(current)::"cc","memory");
 return !bad&&current==expected?current:0;
}
static bool bind_vcpu_architecture(struct firmware_vcpu_execution *vcpu,uint64_t *page){
 const struct cpu_arch_backend backend={
  .vmcs={page,cpu_state_read,cpu_state_write},.identity=cpu_state_identity,
  .fixed={host_pool.bsp.host.caps.cr0_fixed0,host_pool.bsp.host.caps.cr0_fixed1,
   host_pool.bsp.host.caps.cr4_fixed0,host_pool.bsp.host.caps.cr4_fixed1},.controls=&vcpu->mode};
 return syle_vcpu_bind_architecture(&vcpu->state,&backend);
}
static bool vcpu_reg_read(uint64_t g[15],unsigned n,uint64_t*v){return cpu_gpr_read(g,n,v,0,cpu_state_read);}
static bool reg_read(unsigned n,uint64_t*v){return vcpu_reg_read(firmware_vm.bsp.native.gpr,n,v);}
static bool vcpu_reg_write(uint64_t g[15],unsigned n,uint64_t v){return cpu_gpr_write(g,n,v,0,cpu_state_write);}
static bool reg_write(unsigned n,uint64_t v){return vcpu_reg_write(firmware_vm.bsp.native.gpr,n,v);}
static bool mode_commit_failed(void){log_text("OVMF.IRQ mode_commit_failed_effects_not_rolled_back_no_reentry\n");if(firmware_vm.bsp.irq_session.ready){firmware_vm.bsp.irq_session.failed=true;fti_quarantine(&firmware_vm.bsp.irq_session.owner);}return false;}
static bool commit_vcpu_mode(struct cpu_control_state *current,const struct cpu_control_state*n){
 const struct cpu_fixed_bits caps={host_pool.bsp.host.caps.cr0_fixed0,host_pool.bsp.host.caps.cr0_fixed1,
  host_pool.bsp.host.caps.cr4_fixed0,host_pool.bsp.host.caps.cr4_fixed1};
 const struct cpu_vmcs_io io={0,cpu_state_read,cpu_state_write};
 const enum cpu_control_result result=cpu_control_commit(current,n,&caps,&io);
 return result==CPU_CONTROL_COMMITTED||(result==CPU_CONTROL_PARTIAL&&mode_commit_failed());
}
static bool commit_mode(const struct cpu_control_state*n){return commit_vcpu_mode(&firmware_vm.bsp.mode,n);}
static size_t vm_instruction_fetch(struct firmware_vm *vm,uint64_t rip,uint8_t bytes[15]) {
 struct fmm_memory m={.memory=&vm->memory};uint64_t ar,selector;
 if(!rd(0x6800,&m.cr0)||!rd(0x6802,&m.cr3)||!rd(0x6804,&m.cr4)||!rd(0x2806,&m.efer)||
 !rd(0x6808,&m.cs_base)||!rd(0x4816,&ar)||!rd(0x0802,&selector)) {
  log_text("OVMF.CLOCK_APIC io_bytes=vmread_failed\n");return 0;
 }
 m.cs_ar=(uint32_t)ar;m.cs_selector=(uint16_t)selector;
 return fmm_fetch(&m,rip,bytes);
}
static size_t io_instruction_fetch(uint64_t rip,uint8_t bytes[15]) {
 return vm_instruction_fetch(&firmware_vm,rip,bytes);
}
static void io_instruction_diag(uint64_t rip) {
 if(console_sample_quiet)return;
 uint8_t bytes[15];size_t count=io_instruction_fetch(rip,bytes);
 log_text("OVMF.CLOCK_APIC io_bytes rip=");log_hex(rip);log_text(" available=");log_hex(count);
 for(size_t i=0;i<count;i++){log_text(" byte=");log_hex(bytes[i]);}
 log_text("\n");
}
/* CR8 is the virtual task-priority class, not host CR8 or current PPR.
 * This isolated access cannot retire ISR or alter any timer ownership. */
static bool irq_cr8_access(uint64_t rip,uint64_t q,unsigned len,uint64_t flags,
 uint64_t blocking,uint64_t pending_debug,uint32_t vector){
 struct fmm_memory m={.memory=&firmware_vm.memory};
 struct fat_exit e={.rip=rip,.reason=28,.qualification=q,.rflags=flags,
 .blocking=blocking,.pending_debug=pending_debug,.vectoring=vector};
 uint64_t ar,selector,event,primary;bool write=(q&0x30)==0;
 io_instruction_diag(rip);
 if(!firmware_vm.bsp.irq_session.ready||!clock_sync()||!irq_identity()||
 !traced_rd(0x4002,&primary)||!(primary&(UINT64_C(1)<<(write?19:20)))||
 (primary&(UINT64_C(1)<<21))||
 !traced_rd(0x6800,&m.cr0)||!traced_rd(0x6802,&m.cr3)||
 !traced_rd(0x6804,&m.cr4)||!traced_rd(0x2806,&m.efer)||
 !traced_rd(0x6808,&m.cs_base)||!traced_rd(0x4816,&ar)||
 !traced_rd(0x0802,&selector)||!traced_rd(0x681a,&e.dr7)||
 !traced_rd(0x4016,&event)||ar>UINT32_MAX||selector>UINT16_MAX||event>UINT32_MAX)return false;
 m.cs_ar=(uint32_t)ar;m.cs_selector=(uint16_t)selector;e.entry_event=(uint32_t)event;
#ifdef SYLE_WINDOWS_GUEST
 /* Windows raises IRQL using several GPRs. Decode the actual instruction
  * against the VM exit and publish the new TPR only after retiring the MOV. */
 struct lapic *priority=win_irq_active()?&firmware_vm.bsp.lapic.irq:&firmware_vm.bsp.firmware_apic.device.apic.irq;
 bool ready;uint8_t bytes[15];uint64_t value=0;
 unsigned reg=(q>>8)&15;
 if((!win_irq_active()&&!fiap_select(&firmware_vm.bsp.firmware_apic.device,&firmware_vm.bsp.irq_session,&ready))||(selector&3)||event||vector||
    blocking||pending_debug||e.dr7!=0x400||!(flags&2)||(flags&~UINT64_C(0x250ed7))||
    !fboot_cr_encoding(q,len,bytes,fmm_fetch(&m,rip,bytes))||rip>UINT64_MAX-len)return false;
 if(write&&(!vcpu_reg_read(firmware_vm.bsp.native.gpr,reg,&value)||value>15))return false;
 if((flags&0x10000)&&!irq_write(0,0x6820,flags&~UINT64_C(0x10000)))return false;
 if(!irq_write(0,0x681e,rip+len))return false;
 if(write){
  perf_priority("cr8_write",priority->tpr,value<<4,rip);
  priority->tpr=(uint8_t)(value<<4);
  return true;
 }
 return vcpu_reg_write(firmware_vm.bsp.native.gpr,reg,priority->tpr>>4);
#endif
 log_text("OVMF.IRQ CR8_live value64=");log_hex(firmware_vm.bsp.native.gpr[0]);
 log_text(" reserved=");log_hex(firmware_vm.bsp.irq_session.owner.reserved);log_text(" attempt=");log_hex(firmware_vm.bsp.irq_session.active_attempt);
 log_text(" phase=");log_hex(firmware_vm.bsp.irq_session.event.phase);log_text(" last=");log_hex(firmware_vm.bsp.irq_session.owner.last);
 log_text(" deadline=");log_hex(firmware_vm.bsp.irq_session.owner.deadline_bus);log_text(" period=");log_hex(FTI_PERIOD_BUS);
 log_text(" fixed_live_timer_LVT20020_unmasked_no_reconfiguration\n");
 log_text("OVMF.IRQ CR8_access write=");log_hex(write);log_text(" primary=");log_hex(primary);
 log_text(" flags=");log_hex(flags);log_text(" tpr=");log_hex(firmware_vm.bsp.firmware_apic.device.apic.irq.tpr);
 log_text(" ISR=");log_hex(firmware_vm.bsp.irq_session.owner.in_service);log_text(" pending=");log_hex(firmware_vm.bsp.irq_session.owner.pending);log_text("\n");
 enum fat_result result=write?fir8_write(&firmware_vm.bsp.firmware_apic.device,&firmware_vm.bsp.irq_session,firmware_vm.bsp.native.gpr,&m,&e,len,true,0,irq_write):fir8_read(&firmware_vm.bsp.firmware_apic.device,&firmware_vm.bsp.irq_session,firmware_vm.bsp.native.gpr,&m,&e,len,true,0,irq_write);
 log_text("OVMF.IRQ CR8_access result=");log_hex((uint64_t)(int64_t)result);
 log_text(" rax=");log_hex(firmware_vm.bsp.native.gpr[0]);log_text(" tpr=");log_hex(firmware_vm.bsp.firmware_apic.device.apic.irq.tpr);log_text(" ISR=");log_hex(firmware_vm.bsp.irq_session.owner.in_service);
 log_text(" pending=");log_hex(firmware_vm.bsp.irq_session.owner.pending);log_text(" terminal=");log_hex(firmware_vm.bsp.irq_session.owner.terminal);log_text("\n");
 return result==FAT_COMMITTED;
}
/* Software clean bank only: NEVER source guest values from physical DRs. */
static bool debug_read_dispatch(uint64_t rip,uint64_t q,unsigned len,uint64_t flags,
 uint64_t blocking,uint64_t pending_debug,uint32_t vector){
 struct fmm_memory m={.memory=&firmware_vm.memory};struct fcmd_gate controls;
 struct fat_exit e={.rip=rip,.reason=29,.qualification=q,.rflags=flags,
 .blocking=blocking,.pending_debug=pending_debug,.vectoring=vector};
 uint64_t ar,selector,event;
 io_instruction_diag(rip);
 if(!firmware_vm.bsp.debug_read.ready||firmware_vm.bsp.debug_read.failed||!clock_sync()||!irq_identity()||!de_gate(&controls)||
 !traced_rd(0x6800,&m.cr0)||!traced_rd(0x6802,&m.cr3)||!traced_rd(0x6804,&m.cr4)||
 !traced_rd(0x2806,&m.efer)||!traced_rd(0x6808,&m.cs_base)||!traced_rd(0x4816,&ar)||
 !traced_rd(0x0802,&selector)||!traced_rd(0x4016,&event)||ar>UINT32_MAX||selector>UINT16_MAX||event>UINT32_MAX)return false;
 m.cs_ar=(uint32_t)ar;m.cs_selector=(uint16_t)selector;e.entry_event=(uint32_t)event;e.dr7=controls.dr7;
 /* No exception exit has been resumed: reason0 is a permanent stop below. */
 struct fdr_gate gate={.domain=host_pool.bsp.host.vmcs.page,.vmcs=host_pool.bsp.host.vmcs.page,
 .primary_controls=controls.primary_controls,.debugctl=controls.debugctl,.debug_events_absent=true};
 enum fat_result r=fdr_read(&firmware_vm.bsp.debug_read,&gate,firmware_vm.bsp.native.gpr,&m,&e,len,true,0,irq_write);
 log_text("OVMF.IRQ virtual_debug_read q=");log_hex(q);log_text(" result=");log_hex((uint64_t)(int64_t)r);
 log_text(" rax=");log_hex(firmware_vm.bsp.native.gpr[0]);log_text(" actual_dr7=");log_hex(controls.dr7);
 log_text(" primary=");log_hex(controls.primary_controls);log_text(" failed=");log_hex(firmware_vm.bsp.debug_read.failed);
 log_text(" software_values_only_no_host_DR_source\n");
 if(r==FAT_FATAL)mode_commit_failed();
 return r==FAT_COMMITTED;
}
static bool fwcfg_ram_write(void*ctx,uint8_t*target,const uint8_t*bytes,unsigned count){
 (void)ctx;if(!target||!bytes||count>64)return false;
 for(unsigned i=0;i<count;i++)((volatile uint8_t*)target)[i]=bytes[i];
 return true;
}
static bool fwcfg_dispatch(uint64_t rip,uint64_t q,unsigned length,uint64_t flags,uint64_t blocking,uint64_t pending_debug,uint64_t vector){
 struct fmm_memory m={.memory=&firmware_vm.memory};struct fwc_exit e={.rip=rip,.qualification=q,.length=length,.flags=flags,.blocking=blocking,.pending_debug=pending_debug,.vectoring=vector,.info_supported=!!(host_pool.bsp.host.basic&(UINT64_C(1)<<54))};
 uint64_t ar,selector,info,es_ar;
 if(!traced_rd(0x6800,&m.cr0)||!traced_rd(0x6802,&m.cr3)||!traced_rd(0x6804,&m.cr4)||!traced_rd(0x2806,&m.efer)||
 !traced_rd(0x6808,&m.cs_base)||!traced_rd(0x4816,&ar)||!traced_rd(0x0802,&selector)||
 !traced_rd(0x681a,&e.dr7)||!traced_rd(0x4016,&e.entry_event)||!traced_rd(0x6806,&e.es_base)||
 !traced_rd(0x4814,&es_ar)||!traced_rd(0x640a,&e.linear)||!traced_rd(0x440e,&info))return false;
 m.cs_ar=(uint32_t)ar;m.cs_selector=(uint16_t)selector;e.info=(uint32_t)info;e.es_ar=(uint32_t)es_ar;
 if(!clock_sync())return false;
 bool ok=fwc_apply(&firmware_vm.devices.state->firmware_config,firmware_vm.bsp.native.gpr,&m,&e,true,0,fwcfg_ram_write,pic_write);
 log_text("OVMF.CLOCK_APIC fwcfg ok=");log_hex(ok);log_text(" stage=");log_hex(firmware_vm.devices.state->firmware_config.stage);log_text(" info_supported=");log_hex(e.info_supported);log_text(" selector=");log_hex(firmware_vm.devices.state->firmware_config.stream.selector);log_text(" cursor=");log_hex(firmware_vm.devices.state->firmware_config.stream.cursor);log_text(" rcx=");log_hex(firmware_vm.bsp.native.gpr[2]);log_text(" rdi=");log_hex(firmware_vm.bsp.native.gpr[5]);log_text(" info=");log_hex(info);log_text(" es_ar=");log_hex(es_ar);log_text("\n");
 if(!ok)io_instruction_diag(rip);
 return ok;
}
#ifdef SYLE_FIRMWARE_PAUSE
static bool pause_read(void*x,uint32_t field,uint64_t*value){(void)x;return traced_rd(field,value);}
static bool pause_dispatch(void){
 struct fpa_trace trace={0};
#ifdef SYLE_GUEST_SMP
 if(!firmware_vm.bsp.irq_session.ready){
  if(!dirty_admit()||!observation_ok())return false;
 }else
#endif
 if(!firmware_vm.bsp.irq_session.ready||!irq_identity()||!observation_ok())return false;
 enum fat_result result=fpa_handle(&firmware_vm.bsp.pause,&firmware_vm.memory,true,0,pause_read,pic_write,&trace);
 if(!firmware_vm.trace_quiet || result!=FAT_COMMITTED){
 log_text("OVMF.PAUSE result=");log_hex((uint64_t)(int64_t)result);
 log_text(" rip=");log_hex(trace.rip);log_text(" length=");log_hex(trace.length);
 log_text(" flags=");log_hex(trace.flags);log_text(" primary=");log_hex(trace.primary);
 log_text(" secondary=");log_hex(trace.secondary);log_text(" available=");log_hex(trace.available);
 log_text(" byte0=");log_hex(trace.bytes[0]);log_text(" byte1=");log_hex(trace.bytes[1]);
 log_text(" completed=");log_hex(firmware_vm.bsp.pause.completed);log_text(" terminal=");log_hex(firmware_vm.bsp.pause.failed);
 log_text(" same_instruction_and_clock_semantics\n");
 }
 if(result==FAT_FATAL)mode_commit_failed();
 return result==FAT_COMMITTED;
}
#endif
#if defined(SYLE_FIRMWARE_HALT) || defined(SYLE_FIRMWARE_CONSOLE)
#include "../../hvpp/boot/firmware_observe.h"
#endif
#ifdef SYLE_FIRMWARE_HALT
static bool halt_read(void*x,uint32_t f,uint64_t*v){(void)x;return traced_rd(f,v);}
static bool halt_raw_read(void*x,uint32_t f,uint64_t*v){(void)x;return rd(f,v);}
static void halt_log_text(void*x,const char*t){(void)x;log_text(t);}
static void halt_log_hex(void*x,uint64_t v){(void)x;log_hex(v);}
static void halt_on_fatal(void*x){(void)x;mode_commit_failed();}
static struct syle_halt_io firmware_halt_io(void){
 return (struct syle_halt_io){0,halt_supported,halt_read,irq_write,halt_log_text,halt_log_hex,halt_on_fatal};
}
static bool halt_dispatch(void){
 if(!firmware_vm.bsp.irq_session.ready||!irq_identity()||!observation_ok())return false;
 struct syle_halt_io io=firmware_halt_io();
 return syle_halt_dispatch(&firmware_vm.bsp.halt,&firmware_vm.memory,&io,
  firmware_vm.bsp.firmware_apic.reference,firmware_vm.bsp.irq_session.owner.pending,
  firmware_vm.bsp.irq_session.owner.in_service,firmware_vm.bsp.irq_session.owner.deadline_bus);
}
static bool halt_entry_check(void){return syle_halt_entry_check(&firmware_vm.bsp.halt,0,halt_raw_read);}
static bool halt_after_entry(bool proven,bool staged,bool accounted){
 struct syle_halt_io io=firmware_halt_io();
 return syle_halt_after_entry(&firmware_vm.bsp.halt,proven,staged,accounted,&io);
}
#endif
#ifdef SYLE_FIRMWARE_CONSOLE
#if defined(SYLE_FIRMWARE_CONSOLE_PROBE) || defined(SYLE_FIRMWARE_DISK_PROBE)
static bool console_probe_complete;
#endif
static size_t console_io_fetch(void*x,uint64_t rip,uint8_t b[15]){(void)x;return io_instruction_fetch(rip,b);}
static struct syle_console_io firmware_console_io(void){return (struct syle_console_io){0,console_io_fetch,pic_write};}
static bool console_dispatch(uint64_t rip,uint64_t q,unsigned len){
 if(!irq_identity()||!observation_ok())return false;
 struct syle_console_io io=firmware_console_io();bool emitted=false;uint8_t byte=0;
 if(!syle_console_dispatch(&firmware_vm.devices.state->console,firmware_vm.bsp.native.gpr,rip,q,len,&io,&emitted,&byte))return false;
 if(emitted){
  console_live_byte(byte);
#if defined(SYLE_FIRMWARE_CONSOLE_PROBE) || defined(SYLE_FIRMWARE_DISK_PROBE)
  if(firmware_vm.devices.state->console.received>=32 &&
     syle_console_matches(console_output,console_count,"\nSYLE_CONSOLE_OK_20261117\r")>=1 &&
     syle_console_matches(console_output,console_count,"Shell>")>=3)console_probe_complete=true;
#endif
 }
 return true;
}
static bool console_cpu_config(uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 struct syle_console_io io=firmware_console_io();
 return syle_console_cpu_config(&firmware_vm.devices.state->console,firmware_vm.devices.state->pci.pci.address,g,rip,q,len,&io);
}
static bool console_config(uint64_t rip,uint64_t q,unsigned len){return console_cpu_config(firmware_vm.bsp.native.gpr,rip,q,len);}
static bool console_poll(void){return syle_console_poll(&firmware_vm.devices.state->console,0,0);}
#endif
#ifdef SYLE_FIRMWARE_DISK
#include "../../hvpp/boot/persistent_runtime.h"
#include "../../hvpp/boot/firmware_ram_adapter.h"
#include "../../include/syle/host_log.h"

#ifdef SYLE_WINDOWS_GUEST
static bool firmware_irq_line(struct firmware_vm*,unsigned,bool);
static bool win_irq_active(void);
#endif
static bool persistent_irq(struct firmware_vm*,bool);
#ifdef SYLE_BOOT_PERF
static bool persistent_drain(struct firmware_vm*);
/* Transfer the early binding once, retaining driver and DMA ownership. */
static struct host_block_binding boot_store;
void firmware_early_storage(void){
 log_text("EARLY.PAGING_READY storage_probe_begin\n");
 if(!host_block_bind(&boot_store))log_text("EARLY.STORAGE_PROBE_FAILED\n");
}
#endif

static bool persistent_init(struct firmware_vm *vm,struct vro_io io,const uint8_t *seed,size_t n,bool retain){
 const struct syle_persistent_block_ops ops={host_block_bind,host_block_take,host_block_close,vrwt_init};
#ifdef SYLE_BOOT_PERF
 return syle_persistent_init(&vm->devices.backing,vm->devices.disk,io,seed,n,retain,&boot_store,true,&ops);
#else
 return syle_persistent_init(&vm->devices.backing,vm->devices.disk,io,seed,n,retain,0,false,&ops);
#endif
}
static bool persistent_store_close(struct firmware_vm *vm){
 const struct syle_persistent_block_ops ops={.close=host_block_close};
 return syle_persistent_store_close(&vm->devices.backing,&ops);
}
#include "../../hvpp/boot/legacy_disk_runtime.h"
#ifdef SYLE_WINDOWS_GUEST
#include "../arch/x86/code_segment.h"
#endif
#include "../../hvpp/vm/devices/pio_adapters.h"
#include "../arch/x86/vmx/io_instruction.h"
#include "../arch/x86/vmx/retire.h"
#include "../../hvpp/vm/devices/linux_port80.h"
#include "../../hvpp/vm/vcpu/ext/debug.h"
#include "../../hvpp/vm/vcpu/msr.h"
#include "../../hvpp/vm/devices/pit/channel2.h"
#include "../firmware_boot_invlpg.h"
#include "../linux_microcode_model.h"
#include "../../hvpp/vm/vcpu/msr.h"
#include "../firmware_boot_cpu.h"
#include "../../hvpp/vm/vcpu/msr.h"
#include "../firmware_irq_lvt.h"
#include "../firmware_disk.h"
#include "../../hvpp/boot/firmware_ram_adapter.h"
/* Explicit profile adapter: no token replacement of transport APIs. */
static bool disk_transport_init(struct firmware_vm *vm,struct vro_io io,const uint8_t *bytes,size_t size){
#ifdef SYLE_FIRMWARE_PERSISTENT
 bool retain=false;
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 retain=win_warm_restart;
#endif
 return persistent_init(vm,io,bytes,size,retain);
#else
 return vrt_init(vm->devices.disk,io,bytes,size);
#endif
}
static bool disk_transport_config(firmware_disk_device *s,unsigned offset,unsigned width,bool write,uint32_t *value){
#ifdef SYLE_FIRMWARE_PERSISTENT
 return vrwt_config(s,offset,width,write,value);
#else
 return vrt_config(s,offset,width,write,value);
#endif
}
static bool disk_transport_io(firmware_disk_device *s,uint16_t port,unsigned width,bool write,uint32_t *value){
#ifdef SYLE_FIRMWARE_PERSISTENT
 return vrwt_io(s,port,width,write,value);
#else
 return vrt_io(s,port,width,write,value);
#endif
}
static const uint8_t*disk_bytes;static size_t disk_size;
bool firmware_disk_bind(const void*p,size_t n){
 if(disk_bytes||!p||n!=64u*1024u*1024u)return false;
 disk_bytes=p;disk_size=n;return true;
}
static bool disk_port(const struct firmware_vm *vm,uint16_t p){
 return vm->devices.state->disk_attached && vm->devices.disk &&
        syle_ldr_disk_port(vm->devices.disk->bar,vm->devices.disk->probe,vm->devices.disk->command,p);
}
static bool disk_read_field(void*x,uint32_t field,uint64_t*out){(void)x;return rd(field,out);}
static bool disk_cpu_io(struct firmware_vm *vm,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len,bool config){
 struct firmware_block_access *guard=&vm->devices.state->disk_access;
 if(guard->busy){guard->failed=true;return false;}
 if(guard->failed||vm->devices.disk->failed||!len||len>15||rip>UINT64_MAX-len)return false;
 uint8_t b[15];unsigned available=(unsigned)vm_instruction_fetch(vm,rip,b);
 unsigned size=q&7,width=size==3?4:size==1?2:1,port=(q>>16)&65535;
 bool input=(q&8)!=0;
 if(vm->devices.disk->failed||!observation_ok()||!vmx_scalar_io_encoding(q,len,b,available)||
    (!(q&64)&&(uint16_t)g[3]!=port))return false;
 uint32_t value=(uint32_t)g[0];
 if(width<4)value&=(1u<<(width*8))-1;
 if(config){
  unsigned off=(vm->devices.state->pci.pci.address&252)+(port-0xcfc);
  if(!input&&off==16&&width==4&&!syle_ldr_disk_bar_valid(value,vm->devices.state->console.bar))return false;
 }
 /* No guest debug-trap delivery is implemented by this I/O adapter. Capture
  * the restricted event/debug state before any queue or backing-store effect. */
 struct vmx_retirement retirement;
 if(!vmx_capture_quiet_retirement(&retirement,0,disk_read_field))return false;
 guard->busy=true;
#ifdef SYLE_BOOT_PERF
 if(vm->devices.disk->deferred&&!input){
  bool queue_reset=!config&&!value&&(port==vm->devices.disk->bar+8u||port==vm->devices.disk->bar+18u);
  bool stop_dma=config&&((vm->devices.state->pci.pci.address&252)+(port-0xcfc)==4)&&!(value&4);
  if((queue_reset||stop_dma)&&(!persistent_drain(vm)||guard->failed||!guard->busy||vm->devices.disk->failed))goto failed;
 }
#endif
 __typeof__(*vm->devices.disk) next=*vm->devices.disk;bool ok;
 if(config){
  unsigned off=(vm->devices.state->pci.pci.address&252)+(port-0xcfc);
  ok=disk_transport_config(&next,off,width,!input,&value);
 }else{
  unsigned off=port-next.bar;
  if(!input&&off==8&&value){
   uint8_t a[2],u[2];uint64_t base=(uint64_t)value<<12;
   if(!next.io.read(next.io.ctx,base+2050,a,2)||guard->failed||!guard->busy||vm->devices.disk->failed||
      !next.io.read(next.io.ctx,base+4098,u,2)||guard->failed||!guard->busy||vm->devices.disk->failed||
      a[0]||a[1]||u[0]||u[1])goto failed;
  }
#ifdef SYLE_BOOT_PERF
  bool notify=!next.deferred&&!input&&off==16;
  uint64_t start=notify?fmp_tsc():0;
#endif
  ok=disk_transport_io(&next,(uint16_t)port,width,!input,&value);
#ifdef SYLE_BOOT_PERF
  if(notify){
   uint64_t ticks=fmp_tsc()-start;
   vm->devices.state->block_work.ticks+=ticks;
   if(ticks>vm->devices.state->block_work.max_ticks)vm->devices.state->block_work.max_ticks=ticks;
  }
#endif
 }
 if(!ok||guard->failed||!guard->busy||vm->devices.disk->failed||
    !vmx_retire(retirement.flags,retirement.blocking,rip+len,&guard->failed,&guard->busy,0,pic_write)||guard->failed||!guard->busy||vm->devices.disk->failed){vm->devices.disk->failed=true;
#ifdef SYLE_FIRMWARE_PERSISTENT
  vm->devices.disk->backend.failure_line=next.backend.failure_line;
#endif
  vm->devices.disk->backend.failed=true;vfr_abort(&vm->devices.disk_ram);goto failed;}
 *vm->devices.disk=next;
#ifdef SYLE_FIRMWARE_PERSISTENT
 if(!persistent_irq(vm,vrwt_irq(vm->devices.disk))||guard->failed||!guard->busy||vm->devices.disk->failed){vm->devices.disk->failed=true;goto failed;}
#endif
 if(input){uint64_t mask=width==4?UINT32_MAX:(UINT64_C(1)<<(width*8))-1;g[0]=width==4?value:(g[0]&~mask)|value;}
 guard->busy=false;return true;
failed:
 /* Drain may still own a suspended task. Retain its resources; the lifecycle
  * owner must finish cleanup before resetting this guard or reclaiming RAM. */
 guard->failed=true;guard->busy=false;return false;
}

static bool disk_dispatch(uint64_t rip,uint64_t q,unsigned len,bool config){
 return irq_identity()&&disk_cpu_io(&firmware_vm,firmware_vm.bsp.native.gpr,rip,q,len,config);
}
static bool disk_clock_ready(void){return clock_source.sample&&clock_source.properties.verified&&clock_source.properties.invariant&&clock_source.properties.hz==10000000&&firmware_vm.bsp.firmware_apic.epoch==clock_source.properties.epoch;}
static bool disk_linux_msr_supported(uint32_t id){
 return syle_ldr_linux_msr_supported(id);
}
static bool disk_cpu_msr(uint64_t g[15],struct lvs_state *saved,struct lmc_state *microcode,uint64_t rip,unsigned reason,unsigned len){
 uint8_t bytes[15];size_t n=io_instruction_fetch(rip,bytes);uint64_t gs;
 if(len!=2||n<2||bytes[0]!=0x0f||bytes[1]!=(reason==31?0x32:0x30)||!rd(0x6810,&gs))return false;
 uint32_t id=(uint32_t)g[2];
 if(id==0x1a0){
  /* IA32_MISC_ENABLE: fast strings enabled, PEBS and BTS unavailable.
   * Neither CPUID limiting nor execute-disable suppression is enabled. */
  const uint32_t misc_enable=0x1801;
  uint64_t cs;
  if(!rd(0x0802,&cs)||(cs&3))return false;
  if(reason==32&&((uint32_t)g[0]!=misc_enable||(uint32_t)g[3]))return false;
  if(!pic_write(0,0x681e,rip+len))return false;
  if(reason==31){g[0]=misc_enable;g[3]=0;}
  return true;
 }
 if(id==0xc0000101)return lgsc_apply(g,rip,gs,0,reason,len,0,pic_write);
 if(id==0x8b)return lmc_msr(microcode,g,rip,0,reason,len,0,pic_write);
 struct fcp_result basic,ext;uint64_t fs;
 if(!fboot_query(&cpu,disk_clock_ready(),1,0,&basic)||!fboot_query(&cpu,disk_clock_ready(),0x80000001,0,&ext)||!rd(0x680e,&fs))return false;
 if(id>=0x174&&id<=0x176)return lse_apply(g,rip,0,reason,len,basic.d,ext.d,0,disk_read_field,0,pic_write);
 if(id==0x3a||id==0x140){
  /* Feature-control is locked for the lifetime of this guest. */
  if((basic.c&((1u<<5)|(1u<<6)))||basic.a!=0x600||(id==0x3a&&reason!=31)||(reason==32&&((uint32_t)g[0]||(uint32_t)g[3])))return false;
  if(!pic_write(0,0x681e,rip+len))return false;
  if(reason==31){
   g[0]=id==0x3a?1:0;
#ifdef SYLE_NESTED_VMX
   if(id==0x3a&&firmware_vm.nested_enabled)g[0]|=4; /* Locked, VMX permitted outside SMX. */
#endif
   g[3]=0;
  }
  return true;
 }
 return lmbr_apply(g,rip,0,reason,len,basic.d,ext.d,fs,saved,0,pic_write);
}
static bool disk_gs_msr(uint64_t rip,unsigned reason,unsigned len){
 return disk_cpu_msr(firmware_vm.bsp.native.gpr,&firmware_vm.bsp.state,&firmware_vm.bsp.microcode,rip,reason,len);
}
static bool disk_cr_encoding(uint64_t rip,uint64_t q,unsigned len){
 uint8_t bytes[15];size_t n=io_instruction_fetch(rip,bytes);return fboot_cr_encoding(q,len,bytes,n);
}
static bool disk_cpu_invlpg(const uint64_t g[15],uint64_t rip,uint64_t linear,unsigned len,bool scaled_tsc){
 if(rip>UINT64_MAX-len||(((rip+len)>>47)!=0&&((rip+len)>>47)!=0x1ffff))return false;
 uint64_t primary,secondary,eptp;
#ifndef SYLE_WINDOWS_GUEST
 uint8_t bytes[15];size_t n=io_instruction_fetch(rip,bytes);uint64_t regs[16],rsp;
 static const unsigned rm[16]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 if(!rd(0x681c,&rsp))return false;
#endif
 if(!rd(0x4002,&primary)||!(primary&0x200)||
    !rd(0x401e,&secondary)||secondary!=(0xc2|(scaled_tsc?1u<<25:0))||
    !rd(0x201a,&eptp)||eptp!=firmware_vm.memory.eptp)return false;
#ifdef SYLE_WINDOWS_GUEST
 /* VMX supplies both the decoded instruction length and linear address.
  * VPID is disabled by the checked secondary controls, so the next entry
  * invalidates the guest translations on this vCPU. */
 uint64_t cs;
 (void)g;(void)linear;
 if(!len||len>15||!rd(0x0802,&cs)||(cs&3))return false;
#else
 for(unsigned i=0;i<16;i++)regs[i]=i==4?rsp:g[rm[i]];
 if(!fbinv_decode(bytes,n,len,regs,linear))return false;
#ifdef SYLE_RUNTIME_PARALLEL
 /* INVLPG targets this guest CPU. With VPID disabled VM entry already
  * flushes its guest translations. The EPT mappings did not change. */
 if(FW_CPU_COUNT<=32&&!FW_SHARED_INVEPT())return false;
#else
 if(!FW_SHARED_INVEPT())return false;
#endif
#endif
 /* VPID disabled: next entry invalidates guest linear/combined caches. Never
  * issue native INVLPG against the operand in the host address space. */
 return pic_write(0,0x681e,rip+len);
}

static bool disk_invlpg(uint64_t rip,uint64_t linear,unsigned len){
 bool scaled=false;
#ifdef SYLE_WINDOWS_GUEST
 scaled=win_bsp_tsc.sequence!=0;
#endif
 return irq_identity()&&disk_cpu_invlpg(firmware_vm.bsp.native.gpr,rip,linear,len,scaled);
}

static bool disk_cpu_pit2_io(struct firmware_vm *vm,uint64_t *g,uint64_t rip,uint64_t q,unsigned len){
 uint64_t tick;
 if(!syle_ldr_pit_tick(vm->bsp.firmware_apic.reference,vm->bsp.firmware_apic.clock.timer.origin,LPIT_HZ,&tick))return false;
 if(!vm->devices.state->pit2_ready){if(!lpit2_init(&vm->devices.state->pit2,tick))return false;vm->devices.state->pit2_ready=true;}
 return lpit2_io(&vm->devices.state->pit2,g,rip,0,30,q,len,tick,0,pic_write)==LPIT_COMMITTED;
}
static bool disk_pit2_io(uint64_t rip,uint64_t q,unsigned len){
 uint8_t bytes[15];unsigned n=(unsigned)io_instruction_fetch(rip,bytes);
 if(!vmx_scalar_io_encoding(q,len,bytes,n)||!clock_sync()||!irq_identity())return false;
 return disk_cpu_pit2_io(&firmware_vm,firmware_vm.bsp.native.gpr,rip,q,len);
}

static bool disk_debug(uint64_t rip,uint64_t q,unsigned len,uint64_t flags,uint64_t block,uint64_t pending,uint32_t vector){
 (void)debug_read_dispatch;
 struct fcmd_gate gate;uint64_t event,r[16];uint8_t b[15];size_t n=io_instruction_fetch(rip,b);
 if(!clock_sync()||!irq_identity()||!observation_ok()||!de_gate(&gate)||!firmware_vm.bsp.debug_read.ready||firmware_vm.bsp.debug_read.failed||
 block||pending||vector||!rd(0x4016,&event)||event)return false;
 static const unsigned map[16]={0,2,3,1,0,6,4,5,7,8,9,10,11,12,13,14};
 for(unsigned i=0;i<16;i++){if(i==4){if(!rd(0x681c,&r[i]))return false;}else r[i]=firmware_vm.bsp.native.gpr[map[i]];}
#ifdef SYLE_WINDOWS_GUEST
 firmware_vm.bsp.debug.single_step=(firmware_vm.bsp.native.guest_dr6&(1u<<14))!=0;
#endif
 if(!fbd_apply(&firmware_vm.bsp.debug,r,rip,flags,q,len,b,n,0,irq_write)){if(firmware_vm.bsp.debug.failed)firmware_vm.bsp.debug_read.failed=true;return false;}
#ifdef SYLE_WINDOWS_GUEST
 if((q&0x17)==0x16&&firmware_vm.bsp.debug.single_step)
  win_first_exit(&win_step_read_seen,"WIN.DR6 guest_read_BS_rip=",rip);
 if((q&0x17)==6)firmware_vm.bsp.native.guest_dr6=UINT64_C(0xffff0ff0)|((uint64_t)firmware_vm.bsp.debug.single_step<<14);
#endif
 for(unsigned i=0;i<16;i++)if(i!=4)firmware_vm.bsp.native.gpr[map[i]]=r[i];
 return true;
}

#include "../../hvpp/vm/devices/legacy_isa.h"
#include "../linux_pic04_runtime.h"
#ifdef SYLE_WINDOWS_GUEST
static bool firmware_hpet_tick(struct firmware_vm *vm,uint64_t now);
#endif
static bool disk_tick(struct firmware_vm *vm){
 if(!vm->devices.state->legacy_ready)return true;
 uint64_t t;
 if(!syle_ldr_pit_tick(vm->bsp.firmware_apic.reference,vm->bsp.firmware_apic.clock.timer.origin,LPIT_HZ,&t))return false;
#ifdef SYLE_WINDOWS_GUEST
 if(!firmware_hpet_tick(vm,vm->bsp.firmware_apic.reference))return false;
#endif
 return lpd_tick(&vm->devices.state->legacy,t);
}
static bool disk_legacy_init(struct firmware_vm *vm){
#ifdef SYLE_WINDOWS_GUEST
 const uint8_t pic_sources=57; /* timer, PCI serial, ISA UART, block IRQ */
#else
 const uint8_t pic_sources=49; /* timer, ISA UART, block IRQ */
#endif
 if(vm->devices.state->legacy_ready||!lpd_init_sources(&vm->devices.state->legacy,(uint64_t)(uintptr_t)&vm->devices.state->legacy,pic_sources))return false;
#ifdef SYLE_GUEST_SMP
 vm->devices.state->legacy.replay_periodic=true;
#endif
 vm->devices.state->legacy_ready=true;return disk_tick(vm);
}
static bool disk_pic_route(struct firmware_vm *vm,uint64_t primary_caps,bool intercept_db){
 if(vm->bsp.legacy_pic.route_busy){vm->bsp.legacy_pic.route_failed=true;return false;}
 if(vm->bsp.legacy_pic.route_failed)return false;
 if(vm->bsp.legacy_pic.active)return true;
 if(!vm->devices.state->legacy_ready||!irq_identity()||!flq_pic_quiet(&vm->devices.state->pic)||!vm->bsp.irq_session.ready||
 vm->bsp.irq_session.failed||vm->bsp.irq_session.busy||vm->bsp.irq_session.active_attempt||vm->bsp.irq_session.event.phase!=LEI_IDLE||
 !vm->bsp.irq_session.owner.masked||vm->bsp.irq_session.owner.pending||vm->bsp.irq_session.owner.in_service||vm->bsp.irq_session.owner.reserved||
 vm->bsp.irq_window.armed||vm->bsp.halt.halted||!lpd_valid(&vm->devices.state->legacy)||vm->devices.state->legacy.master.initialized||
 vm->devices.state->legacy.master.irr||vm->devices.state->legacy.master.isr||vm->devices.state->legacy.master.reserved.serial)return false;
 /* ICW1 reinitializes the cold source-free master. Preserve the slave's live
  * masks/configuration; PIT and UART state remain in this same device domain. */
 struct lpic_state slave=vm->devices.state->pic;slave.master=255;
 struct lpr_runtime runtime;
 struct fag_state apic=vm->bsp.firmware_apic.device;
 if(!lpr_init(&runtime,&vm->devices.state->legacy.master,primary_caps)||!fag_lint0_route_enable(&apic))return false;
 vm->bsp.legacy_pic.route_busy=true;
 uint64_t bitmap;
 bool read_ok=rd(0x4004,&bitmap);
 if(!vm->bsp.legacy_pic.route_busy)vm->bsp.legacy_pic.route_failed=true;
 if(!read_ok||bitmap>UINT32_MAX||vm->bsp.legacy_pic.route_failed){
  vm->bsp.legacy_pic.route_busy=false;return false;
 }
 /* Route owns #DB/#BP policy and retains the #UD intercept. Preserve other
  * owners, including the debugger's #PF intercept and PFEC controls. */
 uint32_t exceptions=syle_ldr_pic_route_exceptions(bitmap,intercept_db);
 if(!irq_write(0,0x4004,exceptions)||vm->bsp.legacy_pic.route_failed||!vm->bsp.legacy_pic.route_busy){
  vm->bsp.legacy_pic.route_failed=true;vm->bsp.legacy_pic.route_busy=false;return false;
 }
 vm->devices.state->legacy.slave=slave;vm->bsp.legacy_pic.runtime=runtime;
 vm->bsp.firmware_apic.device=apic;
 vm->bsp.legacy_pic.route_busy=false;
 /* Publish route ownership only after the VMCS update succeeds. */
 vm->bsp.legacy_pic.active=true;
 log_text("OVMF.DISK PIC_ExtINT_route enabled old_APIC_timer_masked_no_pending1\n");return true;
}
static bool disk_pic_entry_ok(const struct firmware_vm *vm,uint64_t flags){
 return !vm->bsp.legacy_pic.route_failed&&!vm->bsp.legacy_pic.route_busy&&vm->bsp.legacy_pic.active&&vm->devices.state->legacy_ready&&!vm->bsp.legacy_pic.runtime.failed&&
 vm->bsp.firmware_apic.device.lint0_extint_routed&&!vm->bsp.firmware_apic.device.lint0_extint_deasserted&&
 vm->bsp.firmware_apic.device.apic.lvt[3]==0x700&&(vm->bsp.firmware_apic.device.apic.irq.svr&0x100)&&
 vm->bsp.irq_session.owner.masked&&!vm->bsp.irq_session.owner.pending&&!vm->bsp.irq_session.owner.in_service&&!vm->bsp.irq_session.owner.reserved&&
 !vm->bsp.irq_window.armed&&lpd_entry_ok(&vm->devices.state->legacy,flags);
}
/* REP OUTSB supports buffered COM1 writes. Commit one
 * byte per exit so each device effect has a matching RSI/RCX update and
 * interrupts remain deliverable between repetitions. */
static bool disk_uart_outs_commit(void *context,uint32_t field,uint64_t value){
 (void)value;
 return field==0x681e&&irq_write(0,field,*(const uint64_t*)context);
}
static bool disk_uart_outs(struct firmware_vm *vm,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 uint8_t bytes[15],value;uint64_t ar,selector,flags,gpa;
 struct fmm_memory m={.memory=&vm->memory};
 if(q!=UINT64_C(0x3f80030)||len!=2||rip>UINT64_MAX-2||(uint16_t)g[3]!=0x3f8||
    vm_instruction_fetch(vm,rip,bytes)<2||bytes[0]!=0xf3||bytes[1]!=0x6e||
    !rd(0x6800,&m.cr0)||!rd(0x6802,&m.cr3)||!rd(0x6804,&m.cr4)||!rd(0x2806,&m.efer)||
    !rd(0x6808,&m.cs_base)||!rd(0x4816,&ar)||!rd(0x0802,&selector)||!rd(0x6820,&flags)||
    (selector&3)||(ar&0x6000)!=0x2000)return false;
 m.cs_ar=(uint32_t)ar;m.cs_selector=(uint16_t)selector;
 if(!g[2])return irq_write(0,0x681e,rip+2);
 uint64_t next_si=g[4]+((flags&0x400)?UINT64_MAX:1);
 if(((flags&0x400)?g[4]==0:g[4]==UINT64_MAX)||
    !fmm_translate(&m,g[4],FMM_READ,&gpa)||!fwm_read_ram(&vm->memory,gpa,&value,1))return false;
 uint64_t regs[15],next_rip=g[2]==1?rip+2:rip;
 for(unsigned i=0;i<15;i++)regs[i]=g[i];
 regs[0]=value;
 if(!lpd_uart_io(&vm->devices.state->legacy,regs,rip,UINT64_C(0x3f80000),1,&next_rip,disk_uart_outs_commit))return false;
 g[4]=next_si;g[2]--;
 bool available;uint8_t byte;
 if(!lpd_recv(&vm->devices.state->legacy,&available,&byte))return false;
 if(available)console_live_byte(byte);
 return true;
}
static bool disk_uart_io(struct firmware_vm *vm,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
  if(q&16)return disk_uart_outs(vm,g,rip,q,len);
  if(!lpd_uart_io(&vm->devices.state->legacy,g,rip,q,len,0,irq_write))return false;
  bool available;uint8_t byte;
  if(!lpd_recv(&vm->devices.state->legacy,&available,&byte))return false;
  if(available)console_live_byte(byte);
  return true;
}
static bool disk_legacy_io(struct firmware_vm *vm,uint64_t primary_caps,bool intercept_db,uint64_t rip,uint64_t q,unsigned len,uint64_t flags){
 uint8_t b[15];size_t n=vm_instruction_fetch(vm,rip,b);unsigned p=q>>16;
 if(p==0x3f8&&(q&16))return irq_identity()&&vm_clock_sync(vm)&&disk_tick(vm)&&disk_uart_outs(vm,vm->bsp.native.gpr,rip,q,len);
 if(!vmx_scalar_io_encoding(q,len,b,n)||!irq_identity()||!vm_clock_sync(vm)||!disk_tick(vm))return false;
 if(p==0x80)return lp80_io(&vm->devices.state->post,vm->bsp.native.gpr,rip,0,30,q,len,0,irq_write);
 /* Explicit unpopulated ISA serial slots: open-bus reads and ignored writes. */
 if(syle_ldr_is_unpopulated_serial(p)){
  if((q&7)||!irq_write(0,0x681e,rip+len))return false;
  if(q&8)vm->bsp.native.gpr[0]=(vm->bsp.native.gpr[0]&~UINT64_C(255))|255;
  return true;
 }
 if(p>=0x3f8&&p<=0x3ff){
  return disk_uart_io(vm,vm->bsp.native.gpr,rip,q,len);
 }
 if(p==0x40||p==0x43)return lpd_pit_io(&vm->devices.state->legacy,vm->bsp.native.gpr,rip,q,len,vm->devices.state->legacy.timer.tick,0,irq_write);
 if(!vm->bsp.legacy_pic.active&&(!(q&8)&&p==0x20&&(uint8_t)vm->bsp.native.gpr[0]==0x11)){
  if(!disk_pic_route(vm,primary_caps,intercept_db))return false;
 }
 if(!vm->bsp.legacy_pic.active)return false;
 return lpd_ports(&vm->devices.state->legacy,vm->bsp.native.gpr,rip,q,len,flags,0,irq_write);
}
static bool disk_pic_before(struct firmware_vm *vm,bool*staged){
 struct lei_snapshot snap;uint32_t primary;uint64_t value;
 if(!disk_pic_entry_ok(vm,0)||!irq_snapshot(&snap,&primary)||
 !lpr_before(&vm->bsp.legacy_pic.runtime,&vm->devices.state->legacy.master,&snap,0,disk_read_field,irq_write)||!rd(0x4002,&value))return false;
 vm->bsp.legacy_pic.window=(value&4)!=0;
 *staged=vm->bsp.legacy_pic.runtime.irq.event.phase==LEI_STAGED;
 if(!rd(0x4016,&value)||value!=(*staged?(UINT64_C(0x80000000)|vm->bsp.legacy_pic.runtime.irq.event.vector):0))return false;
 return true;
}
static bool disk_pic_after(struct firmware_vm *vm,bool proven,uint32_t reason,uint32_t vector,bool*receipt){
 bool staged=vm->bsp.legacy_pic.runtime.irq.event.phase==LEI_STAGED;unsigned source=vm->bsp.legacy_pic.runtime.irq.ticket.source;
 if(!lpr_after(&vm->bsp.legacy_pic.runtime,&vm->devices.state->legacy.master,proven?PMG_EXIT:PMG_UNKNOWN,reason,vector,0,irq_write))return false;
 *receipt=staged;
#ifdef SYLE_FIRMWARE_PERSISTENT
 return syle_ldr_pic_after_check(staged,source,true,&vm->bsp.legacy_pic.irq5_receipts);
#else
 return syle_ldr_pic_after_check(staged,source,false,0);
#endif
}
static bool disk_input(void){
 if(!firmware_vm.bsp.legacy_pic.active)return console_poll();
 if(firmware_vm.devices.state->legacy.uart.uart.rc)return true;
 uint8_t status;__asm__ volatile("inb %1,%0":"=a"(status):"Nd"((uint16_t)0x3fd));
 if(status==255||(status&0x1e))return false;
 if(status&1){uint8_t b;bool accepted;__asm__ volatile("inb %1,%0":"=a"(b):"Nd"((uint16_t)0x3f8));if(!lpd_send(&firmware_vm.devices.state->legacy,b,&accepted)||!accepted)return false;}
 return true;
}

static bool disk_cs_identity(uint64_t cs,uint64_t ar){
 bool win_active=false;
#ifdef SYLE_WINDOWS_GUEST
 win_active=(cs&7)&&win_irq_active();
#endif
 return syle_ldr_cs_identity(cs,ar,win_active,firmware_vm.bsp.legacy_pic.active,0,disk_read_field);
}
#ifdef SYLE_WINDOWS_GUEST
static bool persistent_ioapic_irq5(void *ctx,bool level){
 return firmware_irq_line(ctx,5,level);
}
#endif
static bool persistent_irq(struct firmware_vm *vm,bool level){
 return syle_persistent_irq(vm->devices.state->legacy_ready,&vm->devices.state->legacy.master,level,vm,
#ifdef SYLE_WINDOWS_GUEST
                           persistent_ioapic_irq5,
#else
                           0,
#endif
                           pm04_level5);
}
#ifdef SYLE_BOOT_PERF
static void persistent_job(void*);
static bool persistent_busy(const struct firmware_vm *vm){
 const struct syle_persistent_work_ops ops={.busy=firmware_block_work_busy};
 return syle_persistent_busy(&vm->devices.backing,vm->devices.state?&vm->devices.state->block_work:0,vm->devices.disk,&ops);
}
static bool persistent_service(struct firmware_vm *vm){
 const struct syle_persistent_work_ops ops={.service=firmware_block_work_service};
 return syle_persistent_service(&vm->devices.backing,vm->devices.state?&vm->devices.state->block_work:0,
                                vm->devices.disk,persistent_job,vm,&ops);
}
static bool persistent_drain(struct firmware_vm *vm){
 const struct syle_persistent_work_ops ops={firmware_block_work_busy,firmware_block_work_service};
 return syle_persistent_drain(&vm->devices.backing,vm->devices.state?&vm->devices.state->block_work:0,
                              vm->devices.disk,persistent_job,vm,&ops);
}
static bool persistent_drain_adapter(void *context){return persistent_drain(context);}
#endif
static bool persistent_platform_read(void *context,uint32_t field,uint64_t *value){
 (void)context;return rd(field,value);
}
static size_t persistent_platform_fetch(void *context,uint64_t rip,uint8_t bytes[15]){
 (void)context;return io_instruction_fetch(rip,bytes);
}
static struct syle_persistent_platform_io persistent_platform_callbacks(struct firmware_vm *vm){
 return (struct syle_persistent_platform_io){.ctx=vm,.io_fetch=persistent_platform_fetch,
     .vmread=persistent_platform_read,.vmwrite=irq_write,
#ifdef SYLE_BOOT_PERF
     .drain=persistent_drain_adapter,
#endif
 };
}
static bool persistent_cpu_reset(struct firmware_vm *vm,uint64_t *regs,uint64_t rip,uint64_t q,unsigned len){
 const struct syle_persistent_platform_io io=persistent_platform_callbacks(vm);
 return syle_persistent_cpu_reset(&vm->platform_control,&vm->devices.backing,regs,rip,q,len,&io);
}
static bool persistent_reset(uint64_t rip,uint64_t q,unsigned len){
 return persistent_cpu_reset(&firmware_vm,firmware_vm.bsp.native.gpr,rip,q,len);
}
static bool persistent_cpu_config_probe(struct firmware_vm *vm,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 const struct syle_persistent_platform_io io=persistent_platform_callbacks(vm);
 return syle_persistent_cpu_config_probe(&vm->platform_control,&vm->devices.backing,g,rip,q,len,&io);
}
static bool persistent_config_probe(uint64_t rip,uint64_t q,unsigned len){
 return irq_identity()&&persistent_cpu_config_probe(&firmware_vm,firmware_vm.bsp.native.gpr,rip,q,len);
}
#include "firmware_gp_policy.h"
#include "../../hvpp/boot/exception_handler.h"
static bool firmware_exception_read(void *ctx,uint32_t field,uint64_t *value){
 (void)ctx;return rd(field,value);
}
static bool firmware_exception_pending(const struct firmware_vm *vm){
#ifdef SYLE_DEBUG_L1_PF
 return syle_exception_pending(&vm->bsp.gp,&vm->bsp.debug_pf);
#else
 return syle_exception_pending(&vm->bsp.gp,NULL);
#endif
}
#ifdef SYLE_WINDOWS_GUEST
static uint64_t firmware_exception_info(const struct firmware_vm *vm){
#ifdef SYLE_DEBUG_L1_PF
 return syle_exception_info(&vm->bsp.debug_pf);
#else
 (void)vm;
 return syle_exception_info(NULL);
#endif
}
#endif
#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_NESTED_VMX)
static bool firmware_inject_gp(struct firmware_vcpu_execution *vcpu,uint64_t flags){
 return syle_exception_inject_gp(&vcpu->gp,vcpu->legacy_pic.runtime.inflight,vcpu->irq_window.armed,
                                 vcpu->legacy_pic.window,flags,0,firmware_exception_read,pic_write);
}
#endif
#ifndef SYLE_WINDOWS_GUEST
static bool firmware_inject_strict_gp(struct firmware_vm *vm,uint64_t rip,unsigned len){
 struct fbg_exit e={.rip=rip};struct fmm_memory m={.memory=&vm->memory};uint64_t ar,cs,v;
 const uint32_t zero[]={0x4016,0x4018,0x401a,0x4824,0x4826,0x6822};
 if(len!=2||(uint32_t)vm->bsp.native.gpr[2]!=0xce||!irq_identity()||!vm->bsp.legacy_pic.active||
 vm->bsp.legacy_pic.runtime.inflight||vm->bsp.legacy_pic.runtime.irq.event.phase!=LEI_IDLE||vm->devices.state->legacy.master.reserved.serial||
 vm->bsp.irq_window.armed||vm->bsp.legacy_pic.window||vm->bsp.halt.halted)return false;
 for(unsigned i=0;i<sizeof zero/sizeof*zero;i++)if(!rd(zero[i],&v)||v)return false;
 if(!rd(0x6800,&m.cr0)||!rd(0x6802,&m.cr3)||!rd(0x6804,&m.cr4)||!rd(0x2806,&m.efer)||
 !rd(0x6808,&m.cs_base)||!rd(0x4816,&ar)||ar>UINT32_MAX||!rd(0x0802,&cs)||cs>UINT16_MAX||
 !rd(0x681c,&e.rsp)||!rd(0x6818,&e.idtr)||!rd(0x4812,&e.idt_limit)||!rd(0x6816,&e.gdtr)||!rd(0x4810,&e.gdt_limit)||!rd(0x6820,&e.flags))return false;
 m.cs_ar=(uint32_t)ar;m.cs_selector=(uint16_t)cs;
 bool ok=fbg_inject(&vm->bsp.gp,&vm->bsp.gp_history,&m,&e,0,irq_write);
 log_text("OVMF.DISK unsupported_MSR_CE_GP injected=");log_hex(ok);log_text(" count=");log_hex(vm->bsp.gp_history.count);log_text("\n");return ok;
}
#endif
static bool firmware_exception_entry(struct firmware_vm *vm){
 struct syle_exception_entry_state st={
  .gp=&vm->bsp.gp,
#ifdef SYLE_DEBUG_L1_PF
  .debug_pf=&vm->bsp.debug_pf,
#else
  .debug_pf=NULL,
#endif
  .irq_identity_ok=true,
  .pic_inflight=vm->bsp.legacy_pic.runtime.inflight,
  .pic_event_active=vm->bsp.legacy_pic.runtime.irq.event.phase!=LEI_IDLE,
  .pic_reserved_serial=vm->devices.state->legacy.master.reserved.serial!=0,
  .pic_window=vm->bsp.legacy_pic.window,
  .irq_window_armed=vm->bsp.irq_window.armed,
 };
 if(st.gp->pending&&!st.gp->failed&&!st.gp->busy&&(!st.debug_pf||!st.debug_pf->pending))
  st.irq_identity_ok=irq_identity();
 return syle_exception_entry(&st,0,firmware_exception_read);
}
static bool firmware_exception_after(struct firmware_vm *vm,bool proven,uint32_t reason,uint32_t vector,uint32_t interruption){
#ifdef SYLE_WINDOWS_GUEST
 (void)reason;
#ifdef SYLE_DEBUG_L1_PF
 return syle_exception_after(&vm->bsp.gp,&vm->bsp.debug_pf,proven,vector,interruption,0,pic_write);
#else
 return syle_exception_after(&vm->bsp.gp,NULL,proven,vector,interruption,0,pic_write);
#endif
#else
 return proven&&irq_identity()&&fbg_after(&vm->bsp.gp,reason,vector,interruption,0,irq_write);
#endif
}
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
#include "../pci_passthrough.h"
extern uint64_t krnl_boot_acpi_rsdp(void);
static void pci_pt_deliver_pending(void);
static bool pci_pt_cpu_config(unsigned guest_dev,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 uint8_t b[15];unsigned available=(unsigned)io_instruction_fetch(rip,b);
 if(!vmx_scalar_io_encoding(q,len,b,available)||((q&64)==0&&(uint16_t)g[3]!=(uint16_t)(q>>16)))return false;
 unsigned size=q&7,width=size==3?4:size==1?2:1;
 unsigned off=(firmware_vm.devices.state->pci.pci.address&252)+((q>>16)&3);
 uint64_t value=g[0];
 bool need_invept=false;
 if(!pci_pt_config(guest_dev,&value,off,width,(q&8)==0,&firmware_vm.memory,&need_invept))return false;
 if(need_invept&&!FW_SHARED_INVEPT())return false;
 if(!pic_write(0,0x681e,rip+len))return false;
 g[0]=value;
 return true;
}
#endif
#ifdef SYLE_NESTED_VMX
#ifdef SYLE_GUEST_SMP
static bool nested_l1_irq_poll(uint8_t *vector);
static bool nested_l1_irq_accept(uint8_t vector);
#endif
#include "../../hvpp/hv/vmx/nested/nested_vmx.h"
#include "../../hvpp/hv/vmx/nested/vmx_nested_engine.h"
#include "../../hvpp/hv/vmx/nested/vmx_nested_insn.h"
#ifdef SYLE_NESTED_VMX_TIMER
#define NESTED_TIMER_SHIFT SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT /* L1 sees a 10 MHz TSC. */
#endif
static struct vmx_nested_caps_config nested_fw_caps(void){
 struct vmx_nested_caps_config cfg={0};
#ifdef SYLE_WINDOWS_GUEST
 cfg.windows_profile=true;
 cfg.pmu_available=firmware_vm.bsp.native.pmu_available;
 cfg.extra_cr4=firmware_vm.bsp.native.extra_cr4;
#endif
#ifdef SYLE_GUEST_SMP
 cfg.secondary_tsc_scaling=(host_pool.bsp.host.caps.secondary&(UINT64_C(1)<<39))!=0;
#endif
#ifdef SYLE_NESTED_VMX_TIMER
 cfg.vmx_timer_enabled=true;
 cfg.timer_shift=NESTED_TIMER_SHIFT;
#endif
 return cfg;
}
#include "../../hvpp/hv/vmx/nested/vmx_nested_runtime.h"
/* Each L1 CPU owns its VMCS02 and the EPT composed for its active EPTP12.
 * VMCS12 host fields and guest MSR-list addresses stay virtual. */
#include "../../hvpp/hv/vmx/nested/vmx_nested_vmcs_state.h"
#include "../../hvpp/hv/vmx/nested/vmx_nested_shadow_ept.h"
static bool nested_batch_add(struct nested_vmcs_batch *b,uint32_t field,uint64_t value){
 return vmx_nested_batch_add(b,field,value);
}
static bool nested_batch_exec(struct nested_vmcs_batch *b,bool write){
#ifdef SYLE_HOST_PARALLEL
 if(fmp_owner(firmware_vm.nested_current-firmware_vm.nested))return fmp_vmcs_batch(b,write);
#endif
 for(unsigned i=0;i<b->count;i++)
  if(write?!wr(b->entry[i].field,b->entry[i].value):!rd(b->entry[i].field,&b->entry[i].value))return false;
 return true;
}
#ifndef SYLE_WINDOWS_GUEST
static bool nested_page_alloc(void *ctx,struct nested_sparse_page *out){
 struct nested_page_budget *budget=ctx;
 if(budget->pages>=512)return false;
 uint64_t p=alloc(0);if(!p)return false;
 if(p==budget->vmcs||p==host_pool.bsp.host.cpu.page||p==host_pool.bsp.host.vmcs.page||fwm_owned_page(&firmware_vm.memory,p))fatal();
 void *v=map(0,p);
 if(!v||!wb(0,p)){if(!release(0,p))fatal();return false;}
 *out=(struct nested_sparse_page){p,v};budget->pages++;return true;
}
static void nested_page_free(void *ctx,struct nested_sparse_page page){
 struct nested_page_budget *budget=ctx;
 if(!budget->pages||!release(0,page.hpa))fatal();
 budget->pages--;
}
#endif
static bool nested_flush(void *ctx,uint64_t eptp){
 #ifdef SYLE_HOST_PARALLEL
 const struct nested_l1_context *owner=(const void*)((const char*)ctx-
                                                    offsetof(struct nested_l1_context,composed_budget));
 return fmp_nested_invept(owner-firmware_vm.nested,eptp);
#else
 (void)ctx;return host_pool.bsp.ops.invept(host_pool.bsp.ops.context,eptp);
#endif
}

/* L1 RAM remains pinned for the guest lifetime. Within one virtual EPTP
 * hardware may cache translations until INVEPT. No table survives a guest
 * stop, VMXOFF, VMCLEAR or backing release. */
static bool nested_clear(uint64_t page){
#ifdef SYLE_HOST_PARALLEL
 unsigned owner=fmp_owner(firmware_vm.nested_current-firmware_vm.nested);
 if(owner)return fmp_call(owner,FMP_CLEAR,page,0);
#endif
 return host_pool.bsp.ops.vmclear(host_pool.bsp.ops.context,page);
}
static void nested_drop_cpu(void){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 if(ctx->cpu.page&&(!nested_clear(ctx->cpu.page)||
    !release(0,ctx->cpu.page)))fatal();
 ctx->cpu=(__typeof__(ctx->cpu)){0};
 ctx->composed_budget.vmcs=0;
}
#ifdef SYLE_WINDOWS_GUEST
static bool nested_ram_page(void *ctx,uint64_t gpa,uint8_t access,uint64_t *hpa,
                            const uint64_t **view,uint8_t *perms);
static uint64_t nested_sept_alloc(void *c){(void)c;return alloc(0);}
static bool nested_sept_forbid(void *c,uint64_t p,uint64_t vmcs_page){
 (void)c;
 return p==vmcs_page||p==host_pool.bsp.host.cpu.page||p==host_pool.bsp.host.vmcs.page||
        fwm_owned_page(&firmware_vm.memory,p);
}
static uint64_t *nested_sept_map(void *c,uint64_t hpa){(void)c;return map(0,hpa);}
static bool nested_sept_wb(void *c,uint64_t hpa){(void)c;return wb(0,hpa);}
static bool nested_sept_release(void *c,uint64_t hpa){(void)c;return release(0,hpa);}
static bool nested_sept_flush(void *c,uint64_t eptp){
 struct nested_l1_context *ctx=(struct nested_l1_context *)c;
 return nested_flush(&ctx->composed_budget,eptp);
}
static void nested_sept_fatal(void *c){(void)c;fatal();}
static struct vmx_nested_shadow_ept_io nested_sept_io(struct nested_l1_context *ctx){
 return (struct vmx_nested_shadow_ept_io){
  .ctx=ctx,.vmcs_page=ctx?ctx->cpu.page:0,.alloc_page=nested_sept_alloc,
  .is_forbidden_page=nested_sept_forbid,.map_page=nested_sept_map,.wb_page=nested_sept_wb,
  .release_page=nested_sept_release,.flush_ept=nested_sept_flush,.ram_page=nested_ram_page,
  .fatal_abort=nested_sept_fatal,
 };
}
static bool nested_win_ept_reset_ctx(struct nested_l1_context *ctx){
 struct vmx_nested_win_ept_state st={ctx->win_ept.root_hpa,ctx->win_ept.eptp,ctx->win_ept.pages};
 const struct vmx_nested_shadow_ept_io io=nested_sept_io(ctx);
 bool ok=vmx_nested_win_ept_reset(&st,&io);
 ctx->win_ept.root_hpa=st.root_hpa;ctx->win_ept.eptp=st.eptp;ctx->win_ept.pages=st.pages;
 return ok;
}
static bool nested_win_ept_init(struct nested_l1_context *ctx){
 struct vmx_nested_win_ept_state st={ctx->win_ept.root_hpa,ctx->win_ept.eptp,ctx->win_ept.pages};
 const struct vmx_nested_shadow_ept_io io=nested_sept_io(ctx);
 bool ok=vmx_nested_win_ept_init(&st,&io);
 ctx->win_ept.root_hpa=st.root_hpa;ctx->win_ept.eptp=st.eptp;ctx->win_ept.pages=st.pages;
 return ok;
}
#endif
static void nested_drop_ept(void){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
#ifdef SYLE_WINDOWS_GUEST
 if(ctx->win_ept.root_hpa){
  struct vmx_nested_win_ept_state st={ctx->win_ept.root_hpa,ctx->win_ept.eptp,ctx->win_ept.pages};
  const struct vmx_nested_shadow_ept_io io=nested_sept_io(ctx);
  vmx_nested_win_ept_drop(&st,&io);
  ctx->win_ept.root_hpa=st.root_hpa;ctx->win_ept.eptp=st.eptp;ctx->win_ept.pages=st.pages;
 }
#else
 if(ctx->composed.root&&!nested_ept_sparse_destroy(&ctx->composed))fatal();
 if(ctx->composed_budget.pages)fatal();
#endif
 ctx->composed_source=0;
}

static bool nested_ram_page(void *ctx,uint64_t gpa,uint8_t access,uint64_t *hpa,
                            const uint64_t **view,uint8_t *perms){
 (void)ctx;(void)access;
 if((gpa&4095)||!fwm_ram_range(gpa,4096))return false;
 unsigned page=fwm_ram_index(gpa);
 uint64_t p=firmware_vm.memory.ram[page];
 unsigned pd=gpa<FWL_TOP?2:FWM_FLASH_TABLE_START+2+((gpa-FWL_TOP)>>30);
 unsigned slots[]={0,1,pd,4+(page>>9)};
 unsigned indices[]={0,(unsigned)(gpa>>30),(unsigned)((gpa>>21)&511)};
 for(unsigned i=0;i<3;i++){
  const uint64_t *parent=map(0,firmware_vm.memory.tables[slots[i]]);
  if(!parent||parent[indices[i]]!=(firmware_vm.memory.tables[slots[i+1]]|7))return false;
 }
 const uint64_t *pt=map(0,firmware_vm.memory.tables[slots[3]]);
 /* EPT02 currently maps WB RAM only. Reject other EPT01 cache types. */
 if(!pt||pt[page&511]!=(p|0x37)||!fwm_owned_page(&firmware_vm.memory,p))return false;
 *perms=7;*hpa=p;*view=map(0,p);return *view!=NULL;
}

#ifdef SYLE_WINDOWS_GUEST
static bool nested_reset_ram_types(void){
 for(unsigned id=0;id<FW_CPU_COUNT;id++){
  if(!nested_win_ept_reset_ctx(&firmware_vm.nested[id]))return false;
 }
 return true;
}
static bool nested_win_ept_fill_2m(struct nested_l1_context *ctx,uint64_t base,
                                   const struct nested_ept_result *r){
 struct vmx_nested_win_ept_state st={ctx->win_ept.root_hpa,ctx->win_ept.eptp,ctx->win_ept.pages};
 const struct vmx_nested_shadow_ept_io io=nested_sept_io(ctx);
 bool ok=vmx_nested_win_ept_fill_2m(&st,&io,ctx->entry.eptp12,ctx->vmcs.physical_bits,base,r);
 ctx->win_ept.root_hpa=st.root_hpa;ctx->win_ept.eptp=st.eptp;ctx->win_ept.pages=st.pages;
 return ok;
}
#endif

static bool nested_vmcs_io_rd(void *c,uint32_t f,uint64_t *v){(void)c;return rd(f,v);}
static bool nested_vmcs_io_wr(void *c,uint32_t f,uint64_t v){(void)c;return wr(f,v);}
static bool nested_vmcs_io_batch(void *c,struct nested_vmcs_batch *b,bool w){(void)c;return nested_batch_exec(b,w);}
static void nested_vmcs_io_cr_mismatch(void *c,uint64_t cr0,uint64_t cr3,uint64_t cr4,
                                       uint64_t cur0,uint64_t cur3,uint64_t cur4){
 (void)c;
 console_sample_quiet=false;observation_deferred=false;
 log_text("NESTED.host_cr_mismatch cr0=");log_hex(cr0);log_text(" cr3=");log_hex(cr3);
 log_text(" cr4=");log_hex(cr4);log_text(" current_cr0=");log_hex(cur0);
 log_text(" current_cr3=");log_hex(cur3);log_text(" current_cr4=");log_hex(cur4);log_text("\n");
}
static struct vmx_nested_vmcs_io nested_vmcs_io(struct nested_l1_context *ctx){
 struct vmx_nested_vmcs_io io={
  .ctx=ctx,.vmcs_read=nested_vmcs_io_rd,.vmcs_write=nested_vmcs_io_wr,
  .batch_exec=nested_vmcs_io_batch,.on_cr_mismatch=nested_vmcs_io_cr_mismatch,
 };
#ifdef SYLE_WINDOWS_GUEST
 io.windows_profile=true;
 io.switchable_cr4=ctx->l1_native->extra_cr4;
 io.pmu_global_out=&ctx->l1_native->pmu.global;
#endif
 return io;
}
static bool nested_reflect_host(void){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 const struct vmx_nested_vmcs_io io=nested_vmcs_io(ctx);
 return vmx_nested_reflect_host(ctx,&io);
}
static bool nested_save_exit(void){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 const struct vmx_nested_vmcs_io io=nested_vmcs_io(ctx);
 uint32_t encodings[LVP_MAX_FIELDS];
 unsigned count=host_pool.bsp.host.plan.count;
 for(unsigned i=0;i<count&&i<LVP_MAX_FIELDS;i++)encodings[i]=host_pool.bsp.host.plan.fields[i].encoding;
 return vmx_nested_save_exit(ctx,&io,encodings,count);
}
static bool nested_event_has_len(uint64_t info){return vmx_nested_event_has_len(info);}
static bool nested_event_valid(uint64_t info){return vmx_nested_event_valid(info);}
static bool nested_reentry_event(struct nested_l1_context *ctx){
 const struct vmx_nested_vmcs_io io=nested_vmcs_io(ctx);
 return vmx_nested_reentry_event(ctx,&io);
}

#ifdef SYLE_TRACE_L2_CLOCK
/* The fixture sets R10/R11 explicitly before its userspace RDTSC. */
static struct nested_clock_trace {
 uint64_t index,owner,host_ref,host_exit_tsc,offset,guest_tsc;
 struct nested_timer_counters timer;
} nested_clock_trace[64];
static unsigned nested_clock_count;
static void nested_clock_report(void){
 for(unsigned i=0;i<nested_clock_count;i++){
  const struct nested_clock_trace *s=&nested_clock_trace[i];
  log_text("L2.CLOCK index=");log_hex(s->index);
  log_text(" owner=");log_hex(s->owner);
  log_text(" host_ref=");log_hex(s->host_ref);
  log_text(" host_exit_tsc=");log_hex(s->host_exit_tsc);
  log_text(" offset=");log_hex(s->offset);
  log_text(" guest_tsc=");log_hex(s->guest_tsc);log_text("\n");
  log_text("L2.TIMER index=");log_hex(s->index);
  log_text(" l1_expired=");log_hex(s->timer.l1_expired);
  log_text(" l1_late_ticks=");log_hex(s->timer.l1_late_ticks);
  log_text(" l1_max_late=");log_hex(s->timer.l1_max_late);
  log_text(" l1_batched=");log_hex(s->timer.l1_batched);
  log_text(" l1_accept=");log_hex(s->timer.l1_accept);
  log_text(" l1_reflect=");log_hex(s->timer.l1_reflect);
  log_text(" l2_submit=");log_hex(s->timer.l2_submit);
  log_text(" l2_deliver=");log_hex(s->timer.l2_deliver);
  log_text(" l1_vmx_expired=");log_hex(s->timer.l1_vmx_expired);log_text("\n");
 }
}
#endif
static bool nested_rdtsc_sample(void *c,uint64_t *tsc_out){
 (void)c;
 struct lhc_sample sample;
 if(!tsc_source_ready()||!clock_source.sample(clock_source.ctx,&sample)||
    !ftsc_sample(&firmware_vm.tsc,host_pool.bsp.host.vmcs.page,sample.epoch,sample.cpu,sample.tsc))return false;
 *tsc_out=sample.tsc;
 return true;
}
static bool nested_rdtsc(void){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 struct vmx_nested_rdtsc_io io={NULL,nested_vmcs_io_rd,nested_vmcs_io_wr,nested_rdtsc_sample};
 struct vmx_nested_rdtsc_result res={0};
 if(!vmx_nested_emulate_rdtsc(&ctx->vmcs,firmware_vm.tsc.origin,ctx->l1_native->gpr,&io,&res))return false;
#ifdef SYLE_TRACE_L2_CLOCK
 uint64_t tag,index;
 if((res.cs&3)==3&&vcpu_reg_read(ctx->l1_native->gpr,10,&tag)&&
    tag==UINT64_C(0x53594c45434c4b31)&&vcpu_reg_read(ctx->l1_native->gpr,11,&index)&&
    nested_clock_count<sizeof nested_clock_trace/sizeof *nested_clock_trace)
  nested_clock_trace[nested_clock_count++]=(struct nested_clock_trace){
   index,ctx-firmware_vm.nested,res.sample_tsc,ctx->l1_native->exit_tsc,res.offset,res.value,
   nested_timer_counters[ctx-firmware_vm.nested]};
#endif
 return true;
}

/* The L2 i8259 masks IRQ0, issues specific EOI 0x60 and unmasks IRQ0
 * before returning. Measure only complete, uninterrupted sequences. */
static void nested_irq0_report(void);
#ifdef SYLE_KERNEL_DEBUG_NESTED
static void fmg_debug_trace_cr0(struct nested_l1_context *,bool);
static bool nested_debug_cr0_exit(const struct nested_l1_context *ctx){
 return vmx_nested_debug_cr0_exit(ctx->entry.reason,ctx->entry.qualification,(uint32_t)ctx->l1_native->gpr[2]);
}
#endif
static bool nested_execute_slice(void);
#ifdef SYLE_GUEST_SMP
#ifdef SYLE_NESTED_VMX_TIMER
static bool nested_fw_sample_tsc(void *c,uint64_t *tsc_out){
 (void)c;
 struct lhc_sample sample;
 if(!clock_source.sample(clock_source.ctx,&sample))return false;
 *tsc_out=sample.tsc;
 return true;
}
#endif
static bool nested_preempt_ticks(const struct nested_l1_context *ctx,uint64_t *ticks){
 bool windows_profile=false,timer_enabled=false;
 uint64_t timer_deadline=0;
#ifdef SYLE_WINDOWS_GUEST
 windows_profile=true;
#endif
#ifdef SYLE_NESTED_VMX_TIMER
 timer_enabled=ctx->entry.timer_enabled;
 timer_deadline=ctx->entry.timer_deadline;
 return vmx_nested_preempt_ticks(windows_profile,timer_enabled,timer_deadline,
                                 host_pool.bsp.host.caps.timer_shift,NULL,nested_fw_sample_tsc,ticks);
#else
 (void)ctx;
 return vmx_nested_preempt_ticks(windows_profile,timer_enabled,timer_deadline,
                                 host_pool.bsp.host.caps.timer_shift,NULL,NULL,ticks);
#endif
}
#endif

#ifdef SYLE_L2_TSC_SCALING
#define L2_TSC_OFFSET (1u<<3)
#define L2_RDTSC_EXIT (1u<<12)
#define L2_TSC_SCALE (1u<<25)

/* VMCS12 TSC offset stays in 10 MHz units. Only VMCS02 gets the hardware
 * transform. A new or invalid reference epoch falls back to trapped reads. */
static uint32_t nested_tsc_sequence(struct nested_l1_context *ctx,uint64_t *offset){
 const uint32_t sequence=host_pool.reference_clock.verified_sequence;
 return vmx_nested_compute_tsc_sequence(&ctx->vmcs,sequence,m2_hv_ref_sequence_valid(sequence),
                                        host_pool.reference_clock.vmx_multiplier,
                                        host_pool.reference_clock.vmx_offset,firmware_vm.tsc.origin,
                                        host_pool.bsp.host.caps.primary,host_pool.bsp.host.caps.secondary,offset);
}

static bool nested_tsc_batch_add_cb(void *c,uint32_t field,uint64_t value){
 return nested_batch_add((struct nested_vmcs_batch*)c,field,value);
}

static bool nested_tsc_revalidate(struct nested_l1_context *ctx){
 if(!ctx->entry.tsc_sequence||m2_hv_ref_sequence_valid(ctx->entry.tsc_sequence))return true;
 struct nested_vmcs_batch batch={0};
 uint32_t plan_fields[SYLE_VMX_NESTED_MAX_FIELDS];
 uint64_t staged_fields[SYLE_VMX_NESTED_MAX_FIELDS];
 uint32_t staged_sequence=ctx->entry.tsc_sequence;
 const unsigned count=host_pool.bsp.host.plan.count;
 if(count>SYLE_VMX_NESTED_MAX_FIELDS)return false;
 for(unsigned i=0;i<count;i++){
  plan_fields[i]=host_pool.bsp.host.plan.fields[i].encoding;
  staged_fields[i]=ctx->cpu.fields[i];
 }
 if(!vmx_nested_revalidate_tsc_scaling(&staged_sequence,false,plan_fields,count,
                                       staged_fields,&batch,nested_tsc_batch_add_cb)||
    !nested_batch_exec(&batch,true))return false;
 for(unsigned i=0;i<count;i++)ctx->cpu.fields[i]=staged_fields[i];
 ctx->entry.tsc_sequence=staged_sequence;
 return true;
}
#endif

#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
static bool win_msr_list_info(unsigned id,uint64_t *guest_pa,uint64_t *host_pa);
#endif
/* Exit ownership precedes L0 emulation, independently of Guest mode/profile.
 * Secondary controls are effective only when primary bit 31 enables them.
 * Return -1 on unavailable control evidence, 1 for L1, 0 for local handling. */
static int nested_cache_intercept(struct nested_l1_context *ctx){
 uint64_t primary=0;
 bool ok=ctx->entry.reason==54?nvmx_peek(&ctx->vmcs,0x4002,&primary):true;
 return vmx_nested_cache_intercept(ctx->entry.reason,ctx->entry.sec,ok,primary);
}
static bool nested_run_entry(void){
 if(!fwm_cpp_can_enter(&firmware_vm.memory))return false;
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 if(ctx->cache.failed||ctx->cache.busy){ctx->cache.failed=true;return false;}
 ctx->entry=(__typeof__(ctx->entry)){0};
 if(!nvmx_peek(&ctx->vmcs,0x6800,&ctx->entry.guest_cr0)||
    !nvmx_peek(&ctx->vmcs,0x6802,&ctx->entry.guest_cr3)||
    !nvmx_peek(&ctx->vmcs,0x6804,&ctx->entry.guest_cr4)||
    !nvmx_peek(&ctx->vmcs,0x201a,&ctx->entry.eptp12)||
    !nvmx_peek(&ctx->vmcs,0x4014,&ctx->entry.entry_count)||
    !nvmx_peek(&ctx->vmcs,0x4010,&ctx->entry.exit_count)||
    !nvmx_peek(&ctx->vmcs,0x400e,&ctx->entry.store_count))return false;
 uint64_t en,secondary,event,flags,rip,link;
 if(!nvmx_peek(&ctx->vmcs,0x4012,&en)||!nvmx_peek(&ctx->vmcs,0x401e,&secondary)||
    !nvmx_peek(&ctx->vmcs,0x4016,&event)||!nvmx_peek(&ctx->vmcs,0x6820,&flags)||
    !nvmx_peek(&ctx->vmcs,0x681e,&rip)||!nvmx_peek(&ctx->vmcs,0x2800,&link))return false;
 ctx->entry.en=en;ctx->entry.sec=secondary;ctx->entry.event=event;ctx->entry.rip=rip;ctx->entry.link=link;
 ctx->entry.stage=1;
 if((event&0x800007ffu)==0x80000030u){
  ctx->irq0_cost.pending=true;ctx->irq0_cost.eoi=false;
  ctx->irq0_cost.begin=firmware_vm.bsp.firmware_apic.reference;ctx->irq0_cost.ops_begin=ctx->irq0_cost.vmx_ops;
 }
 /* The virtual controls omit LOAD_EFER. For IA-32e entry, inherit
  * L1's guest EFER and set LME/LMA in the L0-owned VMCS02. */
 uint64_t extra_cr4=0;
#ifdef SYLE_WINDOWS_GUEST
 extra_cr4=ctx->l1_native->extra_cr4;
#endif
 const uint32_t ia32e_entry=1u<<9;
 bool long_mode=(en&ia32e_entry)!=0;
 bool unrestricted=false;
#ifdef SYLE_GUEST_SMP
 unrestricted=(secondary&128)&&(host_pool.bsp.host.caps.secondary&(UINT64_C(1)<<39));
#endif
 uint64_t cs_ar,dr7,debugctl;
 if(!nvmx_peek(&ctx->vmcs,0x4816,&cs_ar)||!nvmx_peek(&ctx->vmcs,0x681a,&dr7)||
    !nvmx_peek(&ctx->vmcs,0x2802,&debugctl))return false;
 if(debugctl||(dr7&~UINT64_C(0x400))){
  log_text("NESTED.entry_debug dr7=");log_hex(dr7);log_text(" debugctl=");log_hex(debugctl);log_text("\n");return false;
 }
 if(long_mode){
  uint64_t code=cs_ar&0x16098;
  /* IA-32e is enabled before the AP's far jump to a 64-bit CS, and 64-bit
   * OSes also run 32-bit compatibility-mode user segments. */
  bool compatibility=(code==0x4098||(unrestricted&&code==0x98))&&rip<=UINT32_MAX;
  if((code!=0x2098&&!compatibility)||(flags&(1u<<17)))return false;
 }
 /* Long-mode fetches remain constrained by guest paging and EPT02. */
 if(long_mode){
  if(((rip>>47)!=0&&(rip>>47)!=0x1ffff)||
     (ctx->entry.guest_cr0&~UINT64_C(0x5000e))!=0x80000031||
     (ctx->entry.guest_cr4&~(UINT64_C(0x6d8)|FCM_PCE|extra_cr4))!=0x2020)return false;
 }else if(unrestricted){
  /* An AP enters at its SIPI vector and may run 16-bit or protected-mode
   * trampoline code before switching to IA-32e. EPT02 still owns every
   * instruction fetch and guest page-table walk. */
  if(rip>UINT32_MAX||(ctx->entry.guest_cr0&~UINT64_C(0xe005003f))||
     (ctx->entry.guest_cr4&~(UINT64_C(0x26f8)|FCM_PCE|extra_cr4))||!(ctx->entry.guest_cr4&0x2000))return false;
 }else if(rip>=4096||ctx->entry.guest_cr0!=0x80000031||ctx->entry.guest_cr4!=0x2011)return false;
 uint32_t entry_allowed=4u|ia32e_entry;
#ifdef SYLE_WINDOWS_GUEST
 secondary&=~UINT64_C(32); /* VMCS12 VPID is virtual. */
 if(ctx->l1_native->pmu_available)entry_allowed|=1u<<13;
#endif
 if((en&~entry_allowed)||secondary!=(unrestricted?130u:2u)||!nested_event_valid(event)||link!=UINT64_MAX||
    (ctx->entry.guest_cr3&4095)||(ctx->entry.guest_cr3>>ctx->vmcs.physical_bits)||
    (ctx->entry.eptp12&4095)!=0x1e||(ctx->entry.eptp12>>ctx->vmcs.physical_bits)||
    ctx->entry.entry_count||ctx->entry.exit_count||ctx->entry.store_count)return false;
 static const uint32_t host_fields[]={
  0xc00,0xc02,0xc04,0xc06,0xc08,0xc0a,0xc0c,0x4c00,0x2c00,0x2c02,
  0x6c00,0x6c02,0x6c04,0x6c06,0x6c08,0x6c0a,0x6c0c,0x6c0e,0x6c10,0x6c12,0x6c14,0x6c16};
#ifdef SYLE_WINDOWS_GUEST
 uint64_t inherited_pat;
 if(!rd(0x2804,&inherited_pat)||!win_types(inherited_pat,true))return false;
#endif
 uint64_t host_values[sizeof host_fields/sizeof *host_fields];
 bool fresh=!ctx->cpu.page,loaded=false;
 ctx->entry.stage=2;
 if(ctx->composed_source!=ctx->entry.eptp12)nested_drop_ept();
 if(fresh){
  for(unsigned i=0;i<sizeof host_fields/sizeof *host_fields;i++)
   if(!rd(host_fields[i],&host_values[i]))return false;
  uint64_t page=alloc(0);
  if(!page)return false;
  if(page==host_pool.bsp.host.vmcs.page||page==host_pool.bsp.host.cpu.page||fwm_owned_page(&firmware_vm.memory,page))fatal();
  uint32_t *region=map(0,page);
  if(!region||!wb(0,page)){if(!release(0,page))fatal();return false;}
  for(unsigned i=0;i<1024;i++)region[i]=0;
  region[0]=host_pool.bsp.host.basic&0x7fffffff;
  if(!nested_clear(page))fatal();
  ctx->cpu.page=ctx->composed_budget.vmcs=page;
 }
#ifdef SYLE_WINDOWS_GUEST
 if(!ctx->win_ept.root_hpa&&!nested_win_ept_init(ctx))goto done;
#else
 const struct nested_sparse_ops sparse_ops={nested_page_alloc,nested_page_free,nested_flush};
 if(!ctx->composed.root){
  if(!nested_ept_sparse_init(&ctx->composed,&sparse_ops,&ctx->composed_budget,host_pool.bsp.ops.physical_bits))goto done;
 }
#endif
 ctx->composed_source=ctx->entry.eptp12;
 if(!FW_SWITCH(*ctx->l1_page,ctx->cpu.page))goto done;
 loaded=true;ctx->entry.stage=3;
 if(fresh){
  for(unsigned i=0;i<sizeof host_fields/sizeof *host_fields;i++)
   if(!wr(host_fields[i],host_values[i]))goto done;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
  uint64_t mg=0,mh=0;
  if(win_msr_list_info((unsigned)(ctx-firmware_vm.nested),&mg,&mh)){
   if(!wr(0x2006,mg)||!wr(0x2008,mh)||!wr(0x200a,mg))goto done;
  }
#endif
 }
 struct nested_vmcs_batch batch={0};
#ifdef SYLE_L2_TSC_SCALING
 uint64_t tsc_offset=0;
 if(long_mode)ctx->entry.tsc_sequence=nested_tsc_sequence(ctx,&tsc_offset);
 if(ctx->entry.tsc_sequence&&ctx->cpu.tsc_multiplier!=host_pool.reference_clock.vmx_multiplier){
  if(!nested_batch_add(&batch,0x2032,host_pool.reference_clock.vmx_multiplier))goto done;
  ctx->cpu.tsc_multiplier=host_pool.reference_clock.vmx_multiplier;
 }
#endif
 for(unsigned i=0;i<host_pool.bsp.host.plan.count;i++){
  uint32_t f=host_pool.bsp.host.plan.fields[i].encoding;
  ctx->entry.field=f;
  uint64_t v=host_pool.bsp.host.plan.fields[i].value;
#ifdef SYLE_WINDOWS_GUEST
  if(f==0x401e)v&=~UINT64_C(32); /* flush L2 translations at VM transitions */
#endif
  /* Guest-state fields only. Physical controls always come from the L0 plan. */
  if(((f>>10)&3)==2 && f!=0x482e && f!=0x2804 && f!=0x2806){
   if(!nvmx_peek(&ctx->vmcs,f,&v))goto done;
   if(f==0x6804)v|=0x2000;
  }
  /* Page-table roots resolve through EPT02. Honor KVM's CR3, INVLPG,
   * interrupt-window and PAUSE controls; retain L0's other intercepts. */
  if((long_mode||unrestricted)&&f==0x4002){
   uint64_t primary;
   if(!nvmx_peek(&ctx->vmcs,f,&primary))goto done;
   const uint32_t selective_exits=(1u<<2)|(1u<<9)|(1u<<15)|(1u<<16)|(1u<<30);
   v=(v&~selective_exits)|(primary&selective_exits);
#if NESTED_L1_CPUS > 2
   /* Give the BSP time to send the remaining SIPIs. Once the full
    * parallel group is running, its preemption timers bound spin time. */
   bool yield_on_pause=true;
#ifdef SYLE_RUNTIME_PARALLEL
   yield_on_pause=FMP_HOST_CPUS>4&&!firmware_vm.nested[FW_CPU_COUNT-1].cpu.launched;
#endif
   if(yield_on_pause&&FW_CPU_COUNT>2&&ctx!=firmware_vm.nested&&long_mode&&
      (host_pool.bsp.host.caps.primary&(UINT64_C(1)<<62)))v|=1u<<30;
#endif
  }
  if((long_mode||unrestricted)&&(f==0x6000||f==0x6002||f==0x6004||f==0x6006))
   if(!nvmx_peek(&ctx->vmcs,f,&v))goto done;
#ifdef SYLE_WINDOWS_GUEST
  if(f==0x2804)v=inherited_pat;
#endif
  if(long_mode&&f==0x4012)v|=ia32e_entry;
  if(long_mode&&f==0x2806)v=ctx->l1_mode->efer|0x500;
  if(f==0x4016)v=(event&(1u<<31))?event:0;
  if(f==0x401a&&nested_event_has_len(event)&&
     (!nvmx_peek(&ctx->vmcs,f,&v)||!v||v>15))goto done;
  if(f==0x4018&&(event&(1u<<11))&&!nvmx_peek(&ctx->vmcs,f,&v))goto done;
#ifdef SYLE_WINDOWS_GUEST
  if(f==0x201a)v=ctx->win_ept.eptp;
#else
  if(f==0x201a)v=ctx->composed.eptp;
#endif
#ifdef SYLE_L2_TSC_SCALING
  if(ctx->entry.tsc_sequence){
   if(f==0x4002)v=(v&~L2_RDTSC_EXIT)|L2_TSC_OFFSET;
   if(f==0x401e)v|=L2_TSC_SCALE;
   if(f==0x2010)v=tsc_offset;
  }
#endif
  if(f==0x4004)v=UINT32_MAX;
  if(long_mode&&(f==0x4004||f==0x4006||f==0x4008))
   if(!nvmx_peek(&ctx->vmcs,f,&v))goto done;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
  {
   uint64_t mg=0,mh=0;
   if((f==0x400e||f==0x4010||f==0x4014)&&
      win_msr_list_info((unsigned)(ctx-firmware_vm.nested),&mg,&mh))
    v=LVS_MSR_COUNT;
  }
#endif
  /* Event delivery, the timer and hardware-saved MSRs may have changed
   * outside the reflected VMCS12 state. Always refresh those fields. */
  if(fresh||ctx->cpu.fields[i]!=v||f==0x482e||f==0x2804||f==0x2806||
     f==0x4016||f==0x4018||f==0x401a){
   if(!nested_batch_add(&batch,f,v))goto done;
   ctx->cpu.fields[i]=v;
  }
 }
 if(!nested_batch_exec(&batch,true))goto done;
 ctx->entry.stage=4;
 ctx->entry.long_mode=long_mode;
 ctx->entry.unrestricted=unrestricted;
#ifdef SYLE_NESTED_VMX_TIMER
 uint64_t pin,exit;
 if(!nvmx_peek(&ctx->vmcs,0x4000,&pin)||!nvmx_peek(&ctx->vmcs,0x400c,&exit)||
    (exit&(1u<<22)))goto done; /* VM-exit timer save is not advertised. */
 if(pin&(1u<<6)){
  uint64_t count;
  struct lhc_sample sample;
  if(!nvmx_peek(&ctx->vmcs,0x482e,&count)||!clock_source.sample(clock_source.ctx,&sample)||
     sample.tsc>UINT64_MAX-(count<<NESTED_TIMER_SHIFT))goto done;
  ctx->entry.timer_deadline=sample.tsc+(count<<NESTED_TIMER_SHIFT);
  ctx->entry.timer_enabled=true;
 }
#endif
#ifdef SYLE_TRACE_L2_CLOCK
 if((event&0x800007ffu)==0x800000ecu){
  ctx->entry.trace_timer_pending=true;
  nested_timer_counters[ctx-firmware_vm.nested].l2_submit++;
 }
#endif
#ifdef SYLE_WINDOWS_GUEST
 if(en&(1u<<13)){
  uint64_t guest;
  if(!nvmx_peek(&ctx->vmcs,0x2808,&guest)||!gpm_valid_global(guest))goto done;
  ctx->l1_native->pmu.global=(uint32_t)guest;
 }
#endif
#ifdef SYLE_KERNEL_DEBUG_NESTED
 if(ctx->debug_cr0_exit&&host_debug_trace_cr0())fmg_debug_trace_cr0(ctx,true);
 ctx->debug_cr0_exit=0;
#endif
 return nested_execute_slice();
done:
 if(loaded&&!FW_SWITCH(ctx->cpu.page,*ctx->l1_page))fatal();
 nested_drop_cpu();
 nested_drop_ept();
 return false;
}

#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_GUEST_SMP)
static bool nested_lapic_register(unsigned id,unsigned off,bool write,uint32_t *value);
static bool firmware_hpet_access(struct firmware_vm *vm,unsigned off,unsigned width,bool write,uint64_t value,
                                 void *context,bool (*commit)(void*,uint64_t));
static bool fw_hpet_wr(void *c,uint32_t field,uint64_t value);
static bool win_ioapic_register(unsigned off,bool write,uint32_t *value);
static bool nested_win_cr8(unsigned id,bool write,uint64_t *value);
static bool nested_win_has_event(unsigned id);
static int nested_win_l2_interrupt(unsigned id,uint32_t pin,uint64_t block,
                                   uint64_t rflags,uint64_t *entry_event,
                                   bool *halted,bool *want_window);
static bool nested_win_l2_stage(unsigned id,uint64_t event);
/* The field plan is authoritative across the VMCS02 switch. Update its
 * cached primary controls only after the hardware write has succeeded. */
static uint64_t *nested_irq_window_slot(struct nested_l1_context *ctx,uint32_t field){
 for(unsigned i=0;i<host_pool.bsp.host.plan.count;i++)
  if(host_pool.bsp.host.plan.fields[i].encoding==field)return &ctx->cpu.fields[i];
 return 0;
}
static bool nested_irq_window_read(void *c,uint32_t field,uint64_t *out){
 uint64_t *slot=nested_irq_window_slot(c,field);
 if(!slot)return false;
 *out=*slot;return true;
}
static bool nested_irq_window_write(void *c,uint32_t field,uint64_t value){
 uint64_t *slot=nested_irq_window_slot(c,field);
 if(!slot||!wr(field,value))return false;
 *slot=value;return true;
}
static bool nested_sync_irq_window(struct nested_l1_context *ctx,uint64_t vmcs12_primary,bool want){
 const struct vmx_nested_vmcs_io io={.ctx=ctx,.vmcs_read=nested_irq_window_read,.vmcs_write=nested_irq_window_write};
 return vmx_nested_sync_irq_window(ctx,&io,vmcs12_primary,want);
}
static bool nested_ram_address(uint64_t gpa,unsigned access,uint64_t *l1){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 struct nested_ept_policy policy={ctx->vmcs.physical_bits,true,true};
 struct nested_ept_result r=nested_ept_walk_memory_classified(ctx->entry.eptp12,gpa,
  access,nested_ram_page,0,&policy);
 if(r.status!=NESTED_EPT_OK||!r.leaf_resolved)return false;
 *l1=r.l1_gpa;return true;
}
#include "../../hvpp/boot/hpet_runtime.h"
static bool nested_hpet_reentry(void *context){return nested_reentry_event(context);}
static bool nested_device_access(struct nested_l1_context *ctx,uint64_t base){
 uint64_t cs,ar,rip,gla,flags,block,vector,ds,es,ss,regs[16];
 struct fmm_memory m={.memory=&firmware_vm.memory,.nested_ram=nested_ram_address,
  .advanced_ept_info=!!(host_pool.bsp.host.caps.ept&(UINT64_C(1)<<22))};
 if(!rd(0x0802,&cs)||(cs&3)||!rd(0x4816,&ar)||!(ar&(1u<<13))||
    !rd(0x6808,&m.cs_base)||!rd(0x680a,&ss)||!rd(0x680c,&ds)||!rd(0x6806,&es)||ss||ds||es||
    !rd(0x6800,&m.cr0)||!rd(0x6802,&m.cr3)||!rd(0x6804,&m.cr4)||!rd(0x2806,&m.efer)||
    !rd(0x4408,&vector)||(vector&(1u<<31))||!rd(0x640a,&gla)||!rd(0x681e,&rip)||
    !rd(0x6820,&flags)||(flags&(1u<<8))||!rd(0x4824,&block)||(block&~UINT64_C(0xb)))return false;
 m.cs_ar=ar;m.cs_selector=cs;
 for(unsigned i=0;i<16;i++)if(!vcpu_reg_read(ctx->l1_native->gpr,i,&regs[i]))return false;
 uint8_t bytes[15];struct guest_mmio_mov mov;
 size_t size=fmm_fetch(&m,rip,bytes);
 bool decoded=guest_mmio_mov_decode(bytes,size,rip,regs,&mov);
 if(!decoded||!fmm_nested_device_access(&m,mov.linear,mov.width,mov.write,ctx->entry.qualification,gla,ctx->entry.gpa)){
  console_sample_quiet=false;observation_deferred=false;
  log_text("NESTED.lapic_decode bytes=");log_hex(size);
  uint64_t opcode=0;
  for(unsigned i=0;i<4&&i<size;i++)opcode|=(uint64_t)bytes[i]<<(8*i);
  log_text(" opcode_le=");log_hex(opcode);log_text(" gla=");log_hex(gla);
  if(decoded){log_text(" decoded_linear=");log_hex(mov.linear);log_text(" width=");log_hex(mov.width);}
  log_text("\n");return false;
 }
 unsigned off=ctx->entry.gpa&4095;
 uint64_t value64=mov.store_value;
 if(base==UINT64_C(0xfee00000)){
  uint32_t value32=(uint32_t)value64;
  if(mov.width!=4||!nested_lapic_register(ctx-firmware_vm.nested,off,mov.write,&value32))return false;
  value64=value32;
 }else if(base==UINT64_C(0xfec00000)){
  uint32_t value32=(uint32_t)value64;
  if(mov.width!=4||!win_irq_active()||!win_ioapic_register(off,mov.write,&value32))return false;
  value64=value32;
 }else if(base==UINT64_C(0xfed00000)){
  struct syle_hpet_nested_commit commit={&mov,flags,block,ctx->l1_native->gpr,
   &firmware_vm.devices.state->hpet_access,0,fw_hpet_wr,ctx,nested_hpet_reentry};
  return firmware_hpet_access(&firmware_vm,off,mov.width,mov.write,value64,&commit,syle_hpet_commit_nested);
 }else return false;
 if(!mov.write&&!vcpu_reg_write(ctx->l1_native->gpr,mov.reg,value64))return false;
 return (!(flags&0x10000)||wr(0x6820,flags&~UINT64_C(0x10000)))&&
        (!(block&3)||wr(0x4824,block&~UINT64_C(3)))&&
        wr(0x681e,mov.next_rip)&&nested_reentry_event(ctx);
}
#endif

static bool nested_cache_barrier_cb(void *c){
 (void)c;
#ifdef SYLE_WINDOWS_GUEST
 return guest_cache_barrier(0);
#else
 return false;
#endif
}
static bool nested_cache_maintain_cb(void *c,bool *attempted){(void)c;return cache_maintain(attempted);}
static bool nested_cache_wr_cb(void *c,uint32_t f,uint64_t v){(void)c;return pic_write(0,f,v);}
static bool nested_cache_reentry_cb(void *c){return nested_reentry_event((struct nested_l1_context*)c);}
static bool nested_cache_complete(struct nested_l1_context *ctx,uint64_t next,uint64_t flags,uint64_t blocking,bool ordering_only){
 struct vmx_nested_cache_io io={ctx,nested_cache_barrier_cb,nested_cache_maintain_cb,nested_cache_wr_cb,nested_cache_reentry_cb};
 bool use_ordering=false;
#ifdef SYLE_WINDOWS_GUEST
 use_ordering=ordering_only;
#else
 (void)ordering_only;
#endif
 return vmx_nested_cache_complete(&ctx->cache.failed,&ctx->cache.busy,next,flags,blocking,use_ordering,&io);
}

#ifdef SYLE_KERNEL_DEBUG_NESTED
static void fmg_debug_nested_exit(void);
static bool fmg_debug_read_entry(uint64_t,uint64_t *);
#endif
static bool nested_execute_slice(void){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 bool long_mode=ctx->entry.long_mode,unrestricted=ctx->entry.unrestricted,reflect=false;
 ctx->entry.suspended=false;
 uint32_t previous_resume=ctx->l1_native->resume;
 unsigned attempt=0,limit=long_mode?32768u:32u;
#ifdef SYLE_GUEST_SMP
 if(limit>256)limit=256;
#endif
 for(;attempt<limit;attempt++){
  ctx->entry.attempt=attempt;
  enum lvs_result outcome;
  bool was_prefetched=false;
#ifdef SYLE_HOST_PARALLEL
  if(ctx->entry.prefetched){
   outcome=ctx->entry.outcome;
   ctx->entry.prefetched=false;
   was_prefetched=true;
  }else
#endif
  {
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_GUEST_SMP)
   if(long_mode&&win_irq_active()){
    uint64_t pin,primary,rflags,block,entry_event;
    bool want_window=false;
    if(!nvmx_peek(&ctx->vmcs,0x4000,&pin)||!nvmx_peek(&ctx->vmcs,0x4002,&primary)||
       !rd(0x6820,&rflags)||!rd(0x4824,&block)||!rd(0x4016,&entry_event))break;
    int irq_state=nested_win_l2_interrupt(ctx-firmware_vm.nested,(uint32_t)pin,block,
                                          rflags,&entry_event,&ctx->entry.halted,&want_window);
    if(irq_state<0)break;
    if(irq_state==2){attempt=limit;break;}
    if(irq_state==1&&!nested_win_l2_stage(ctx-firmware_vm.nested,entry_event))break;
    if(!nested_sync_irq_window(ctx,primary,want_window))break;
   }
#endif
#ifdef SYLE_L2_TSC_SCALING
   if(!nested_tsc_revalidate(ctx))break;
#endif
#ifdef SYLE_GUEST_SMP
   uint64_t ticks;
   if(!nested_preempt_ticks(ctx,&ticks)||!wr(0x482e,ticks))break;
#endif
   ctx->l1_native->resume=ctx->cpu.launched;
#ifdef SYLE_HOST_PARALLEL
   outcome=fmp_nested_run(ctx,attempt==0);
#else
   outcome=firmware_run_cpu((unsigned)(ctx-firmware_vm.nested),0,ctx->l1_state,ctx->l1_ops,0,0);
#endif
   ctx->l1_native->resume=previous_resume;
  }
  if(!safe())fatal();
  if(outcome!=LVS_EXIT||ctx->l1_native->entry_status!=1){
   rd(0x4400,&ctx->entry.vm_instruction_error);break;
  }
  ctx->cpu.launched=true;
  if(!rd(0x4402,&ctx->entry.reason)||!rd(0x6400,&ctx->entry.qualification))break;
#ifdef SYLE_KERNEL_DEBUG_NESTED
  if(host_debug_trace_cr0()&&nested_debug_cr0_exit(ctx)){
   ctx->debug_cr0_exit=ctx->entry.reason+1;
   fmg_debug_trace_cr0(ctx,false);
  }
  if(host_debug_take_nested_break(ctx->entry.reason))
   host_debug_stop("L2 VM exit before dispatch",fmg_debug_nested_exit,fmg_debug_read_entry);
#endif
  ctx->entry.entered=!(ctx->entry.reason>>31);
  if(!ctx->entry.entered)break;
#ifdef SYLE_TRACE_L2_CLOCK
  if(ctx->entry.trace_timer_pending){
   uint64_t vectoring;
   if(!rd(0x4408,&vectoring))break;
   if((vectoring&0x800007ffu)!=0x800000ecu){
    nested_timer_counters[ctx-firmware_vm.nested].l2_deliver++;
    ctx->entry.trace_timer_pending=false;
   }
  }
#endif
  int cache_intercept=nested_cache_intercept(ctx);
  if(cache_intercept<0)break;
  if(cache_intercept){reflect=nested_save_exit();break;}
  if(ctx->entry.reason==29){
   uint64_t primary,regs[16],ip,fl,sz,cs;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<23)){reflect=nested_save_exit();break;}
   if(!rd(0x0802,&cs)||(cs&3)||!rd(0x681e,&ip)||!rd(0x6820,&fl)||!rd(0x440c,&sz))break;
   for(unsigned i=0;i<16;i++)if(!vcpu_reg_read(ctx->l1_native->gpr,i,&regs[i]))goto done;
   if(!fbd_apply_qualified(ctx->debug,regs,ip,fl,ctx->entry.qualification,sz,0,irq_write))break;
   unsigned reg=(ctx->entry.qualification>>8)&15;
   if((ctx->entry.qualification&16)&&reg!=4&&!vcpu_reg_write(ctx->l1_native->gpr,reg,regs[reg]))break;
   if(!wr(0x4016,0))break;
   continue;
  }
#ifdef SYLE_WINDOWS_GUEST
  if(ctx->entry.reason==15){
   uint64_t primary,cs,ip,len,count,flags;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<11)){reflect=nested_save_exit();break;}
   if(!rd(0x0802,&cs)||!rd(0x681e,&ip)||!rd(0x440c,&len)||len!=2||!rd(0x6820,&flags))break;
   if(!gpm_rdpmc(&ctx->l1_native->pmu,ctx->l1_native->pmu_available,ctx->l1_native->gpr[2],
                 cs&3,ctx->entry.guest_cr4,&count)){
    if(!wr(0x4018,0)||!wr(0x4016,0x80000b0d))break;
   }else{
    ctx->l1_native->gpr[0]=(uint32_t)count;
    ctx->l1_native->gpr[3]=count>>32;
    if(!wr(0x681e,ip+len)||!wr(0x6820,flags&~UINT64_C(0x10000))||!wr(0x4016,0))break;
   }
   continue;
  }
#endif
  if(ctx->entry.reason==16){
   uint64_t primary;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<12)){reflect=nested_save_exit();break;}
   if(!nested_rdtsc()||!wr(0x4016,0))break;
   continue;
  }
#ifdef SYLE_WINDOWS_GUEST
  if(ctx->entry.reason==54&&long_mode){
   uint64_t cs,ip,len,flags,blocking;
   if(ctx->entry.qualification||!rd(0x0802,&cs)||(cs&3)||!rd(0x681e,&ip)||
      !rd(0x440c,&len)||len!=2||ip>UINT64_MAX-len||!rd(0x6820,&flags)||
      (flags&(1u<<8))||!rd(0x4824,&blocking)||(blocking&~UINT64_C(0xb))||
      (blocking&3)==3||((blocking&1)&&!(flags&0x200)))break;
   /* Legacy ordering-only policy; device coherency is not established here. */
   if(!nested_cache_complete(ctx,ip+len,flags,blocking,true))break;
   continue;
  }
#endif
  if(ctx->entry.reason==54&&unrestricted&&!long_mode){
   uint64_t ip,len;
   if(ctx->entry.qualification||!rd(0x681e,&ip)||!rd(0x440c,&len)||len!=2||ip>UINT64_MAX-len||
      !nested_cache_complete(ctx,ip+len,0,0,false))break;
   continue;
  }
#if NESTED_L1_CPUS > 2
  if(ctx->entry.reason==40){
   uint64_t primary,len,rip,flags;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<30)){reflect=nested_save_exit();break;}
   if(!rd(0x440c,&len)||!len||len>15||!rd(0x681e,&rip)||rip>UINT64_MAX-len||
      !rd(0x6820,&flags)||!wr(0x681e,rip+len)||!wr(0x6820,flags&~UINT64_C(0x10000))||
      !nested_reentry_event(ctx))break;
   /* Yield immediately. Give peers a bounded head start when the AP
    * cannot receive L2 interrupts, as at Linux's early CPU barriers. */
   if(!(flags&0x200))ctx->pause_backoff=8;
   attempt=limit;
   break;
  }
#endif
  if(ctx->entry.reason==52){
#ifdef SYLE_GUEST_SMP
#ifdef SYLE_NESTED_VMX_TIMER
   if(ctx->entry.timer_enabled){
    struct lhc_sample sample;
    if(!clock_source.sample(clock_source.ctx,&sample))break;
    if(sample.tsc>=ctx->entry.timer_deadline){
     reflect=nested_save_exit();
#ifdef SYLE_TRACE_L2_CLOCK
     if(reflect)nested_timer_counters[ctx-firmware_vm.nested].l1_vmx_expired++;
#endif
     break;
    }
   }
#endif
   if(!nested_reentry_event(ctx))break;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_GUEST_SMP)
   if(was_prefetched&&nested_win_has_event(ctx-firmware_vm.nested))continue;
#else
   (void)was_prefetched;
#endif
   attempt=limit;
   break;
#else
   (void)was_prefetched;
   break;
#endif
  }
  if(ctx->entry.reason==7){
   uint64_t primary;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<2)){reflect=nested_save_exit();break;}
   if(!nested_reentry_event(ctx))break;
   continue;
  }
  if(ctx->entry.reason==12){
   uint64_t primary,len,rip,flags,block;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<7)){reflect=nested_save_exit();break;}
   if(!rd(0x440c,&len)||len!=1||!rd(0x681e,&rip)||rip>UINT64_MAX-1||
      !rd(0x6820,&flags)||(flags&(1u<<8))||!rd(0x4824,&block)||(block&~UINT64_C(0xb))||
      ((flags&0x10000)&&!wr(0x6820,flags&~UINT64_C(0x10000)))||
      ((block&3)&&!wr(0x4824,block&~UINT64_C(3)))||
      !wr(0x681e,rip+1)||!nested_reentry_event(ctx))break;
   ctx->entry.halted=true;
   ctx->entry.halt_if=(flags&0x200)!=0;
   attempt=limit;
   break;
  }
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_GUEST_SMP)
  if(ctx->entry.reason==28&&long_mode&&(ctx->entry.qualification&15)==8&&win_irq_active()){
   uint64_t primary,cs,ip,len,flags,block,value=0;
   unsigned access=(ctx->entry.qualification>>4)&3,reg=(ctx->entry.qualification>>8)&15;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if((primary&(1u<<(access?20:19)))||
      (rd(0x6820,&flags)&&(flags&(1u<<8)))){reflect=nested_save_exit();break;}
   if((ctx->entry.qualification&~UINT64_C(0xf3f))||access>1||!rd(0x0802,&cs)||(cs&3)||
      !rd(0x681e,&ip)||!rd(0x440c,&len)||!len||len>15||ip>UINT64_MAX-len||
      !rd(0x6820,&flags)||!rd(0x4824,&block)||(block&~UINT64_C(0xb)))break;
   if(access==0){
    if(!vcpu_reg_read(ctx->l1_native->gpr,reg,&value))break;
    if(value>15){if(!wr(0x4018,0)||!wr(0x4016,0x80000b0d))break;continue;}
    if(!nested_win_cr8(ctx-firmware_vm.nested,true,&value))break;
   }else{
    if(!nested_win_cr8(ctx-firmware_vm.nested,false,&value)||
       !vcpu_reg_write(ctx->l1_native->gpr,reg,value))break;
   }
   if(((flags&0x10000)&&!wr(0x6820,flags&~UINT64_C(0x10000)))||
      ((block&3)&&!wr(0x4824,block&~UINT64_C(3)))||
      !wr(0x681e,ip+len)||!nested_reentry_event(ctx))break;
   continue;
  }
#endif
  if(ctx->entry.reason!=48){
   if(ctx->entry.reason==18||ctx->entry.reason==30||ctx->entry.reason==10||
      ctx->entry.reason==55||ctx->entry.reason==14||ctx->entry.reason==28||ctx->entry.reason==31||ctx->entry.reason==32)reflect=nested_save_exit();
   if(ctx->entry.reason==0){
    uint64_t info,bitmap;
    if(rd(0x4404,&info)&&(info&0x800007ffu)==0x8000030du&&
       nvmx_peek(&ctx->vmcs,0x4004,&bitmap)&&(bitmap&(1u<<13)))reflect=nested_save_exit();
   }
   break;
  }
  if(!rd(0x2400,&ctx->entry.gpa))break;
  struct nested_ept_policy policy={ctx->vmcs.physical_bits,false,false};
#ifdef SYLE_WINDOWS_GUEST
  /* Split L1 large leaves into independently validated 4K EPT02 mappings. */
  policy.allow_2m=true;policy.allow_1g=true;
#endif
  uint64_t base=ctx->entry.gpa&~UINT64_C(4095);
  struct nested_ept_result resolved=nested_ept_walk_memory_classified(ctx->entry.eptp12,base,
    1,nested_ram_page,0,&policy);
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_GUEST_SMP)
  /* EPT12 reached a device leaf. Never give EPT02 a host device page. */
  if(resolved.status==NESTED_EPT_L0_BACKING_DENIED&&resolved.leaf_resolved&&
     (resolved.l1_gpa==UINT64_C(0xfee00000)||resolved.l1_gpa==UINT64_C(0xfed00000)||
      resolved.l1_gpa==UINT64_C(0xfec00000))){
   unsigned access=ctx->entry.qualification&7;
   if((access&resolved.effective12)!=access)resolved.status=NESTED_EPT_L1_DENIED;
   else if((access==1||access==2)&&nested_device_access(ctx,resolved.l1_gpa))continue;
  }
#endif
  resolved=nested_sparse_walk_access(resolved,ctx->entry.qualification&7);
  ctx->entry.walk_status=resolved.status;
  if(resolved.status==NESTED_EPT_MISCONFIG){
   /* KVM encodes MMIO in deliberately misconfigured EPT12 entries. */
   ctx->entry.reason=49;ctx->entry.qualification=0;
   reflect=nested_save_exit();break;
  }
  if(resolved.status==NESTED_EPT_L1_DENIED){
   ctx->entry.qualification=(ctx->entry.qualification&0x187)|((uint64_t)resolved.effective12<<3);
   reflect=nested_save_exit();break;
  }
  if(resolved.status!=NESTED_EPT_OK)break;
#ifdef SYLE_WINDOWS_GUEST
  if(!nested_win_ept_fill_2m(ctx,base,&resolved)){
   console_sample_quiet=false;observation_deferred=false;
   log_text("NESTED.fill l1_gpa=");log_hex(resolved.l1_gpa);log_text(" leaf_type=");log_hex(resolved.leaf_type);
   log_text(" ignore_pat=");log_hex(resolved.ignore_pat);log_text(" walk_type=");log_hex(resolved.walk_type);
   log_text(" perms12=");log_hex(resolved.effective12);log_text(" perms02=");log_hex(resolved.effective02);
   log_text("\n");break;
  }
#else
  /* Keep the composed EPT bounded as the guest touches fresh pages. */
  if(ctx->composed_budget.pages>502&&!nested_ept_sparse_reset(&ctx->composed))break;
  ctx->entry.fill_status=nested_ept_sparse_fill(&ctx->composed,base,&resolved);
  if(ctx->entry.fill_status==NESTED_SPARSE_EXISTS){
   /* L1 can relax a cached read-only SPTE without an explicit flush. */
   if(!nested_ept_sparse_reset(&ctx->composed))break;
   ctx->entry.fill_status=nested_ept_sparse_fill(&ctx->composed,base,&resolved);
  }
  if(ctx->entry.fill_status!=NESTED_SPARSE_OK){
   console_sample_quiet=false;observation_deferred=false;
   log_text("NESTED.fill l1_gpa=");log_hex(resolved.l1_gpa);log_text(" leaf_type=");log_hex(resolved.leaf_type);
   log_text(" ignore_pat=");log_hex(resolved.ignore_pat);log_text(" walk_type=");log_hex(resolved.walk_type);
   log_text(" perms12=");log_hex(resolved.effective12);log_text(" perms02=");log_hex(resolved.effective02);
   log_text("\n");break;
  }
#endif
  if(!nested_reentry_event(ctx))break;
 }
#ifdef SYLE_GUEST_SMP
 if(attempt==limit){
   uint64_t pin,exit;
   uint8_t vector;
   if(nvmx_peek(&ctx->vmcs,0x4000,&pin)&&(pin&1)&&
      nvmx_peek(&ctx->vmcs,0x400c,&exit)&&(exit&(1u<<15))&&
      nested_l1_irq_poll(&vector)){
    /* ACK-on-exit consumes the selected L1 LAPIC interrupt. Report its
     * real vector to KVM after committing the saved L2 state. */
    ctx->entry.reason=1;
    ctx->entry.interrupt_vector=vector;
    reflect=nested_save_exit()&&nested_l1_irq_accept(vector);
    goto done;
   }
   /* L0's timer expires while L2 owns the register bank. Keep VMCS02
    * parked and switch the other L1 CPU in. The virtual KVM entry only
    * completes when a real L2 exit is reflected to the owning L1 CPU. */
   ctx->entry.suspended=true;
   if(!FW_SWITCH(ctx->cpu.page,*ctx->l1_page))fatal();
   return true;
 }
#endif
done:
 if(reflect&&ctx->irq0_cost.pending&&ctx->entry.reason==30){
  uint64_t q=ctx->entry.qualification;
  if((q&0xffff003f)==0x00200000&&(uint8_t)ctx->l1_native->gpr[0]==0x60)ctx->irq0_cost.eoi=true;
  if(ctx->irq0_cost.eoi&&(q&0xffff003f)==0x00210000&&!(ctx->l1_native->gpr[0]&1)){
   uint64_t ticks=firmware_vm.bsp.firmware_apic.reference-ctx->irq0_cost.begin;
   ctx->irq0_cost.pending=false;ctx->irq0_cost.elapsed+=ticks;ctx->irq0_cost.samples++;
   ctx->irq0_cost.ops_total+=ctx->irq0_cost.vmx_ops-ctx->irq0_cost.ops_begin;
   if(ticks>=40000)ctx->irq0_cost.over_period++;
   if(ctx->irq0_cost.samples==256||ctx->irq0_cost.samples==1024)nested_irq0_report();
  }
 }
 if(!reflect)rd(0x681e,&ctx->entry.exit_rip);
 if(!FW_SWITCH(ctx->cpu.page,*ctx->l1_page))fatal();
 if(reflect)reflect=nested_reflect_host();
 if(!reflect){nested_drop_cpu();nested_drop_ept();}
 return reflect;
}

#ifdef SYLE_GUEST_SMP
static bool nested_resume_slice(void){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 if(ctx->cache.failed||ctx->cache.busy){ctx->cache.failed=true;return false;}
 if(!ctx->entry.suspended||!FW_SWITCH(*ctx->l1_page,ctx->cpu.page))return false;
 return nested_execute_slice();
}
#endif
_Static_assert(16+sizeof firmware_vm.nested_current->vmcs.fields<=4096,"cleared VMCS12 fits one page");
static bool nested_fw_vmcs_rd(void *c,uint32_t f,uint64_t *v){(void)c;return rd(f,v);}
static bool nested_fw_vmcs_wr(void *c,uint32_t f,uint64_t v){(void)c;return wr(f,v);}
static bool nested_fw_gpr_rd(void *c,unsigned r,uint64_t *v){(void)c;return vcpu_reg_read(firmware_vm.nested_current->l1_native->gpr,r,v);}
static bool nested_fw_gpr_wr(void *c,unsigned r,uint64_t v){(void)c;return vcpu_reg_write(firmware_vm.nested_current->l1_native->gpr,r,v);}
static bool nested_fw_cs_id(void *c,uint64_t cs,uint64_t ar){(void)c;return disk_cs_identity(cs,ar);}
static size_t nested_fw_fetch(void *c,uint64_t rip,uint8_t out[15]){(void)c;return io_instruction_fetch(rip,out);}
static bool nested_fw_xlat(void *c,uint64_t ea,bool w,uint64_t *gpa){
 (void)c;
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 struct fmm_memory m={.memory=&firmware_vm.memory,.cr0=ctx->l1_mode->cr0,.cr3=ctx->l1_mode->cr3,
  .cr4=ctx->l1_mode->cr4,.efer=ctx->l1_mode->efer};
 uint64_t ar,cs;
 if(!rd(0x4816,&ar)||!rd(0x0802,&cs)||!rd(0x6808,&m.cs_base))return false;
 m.cs_ar=ar;m.cs_selector=cs;
 return fmm_translate(&m,ea,w?FMM_WRITE:FMM_READ,gpa);
}
static bool nested_fw_ram_range(void *c,uint64_t gpa,size_t len){(void)c;return fwm_ram_range(gpa,len);}
static bool nested_fw_read_ram(void *c,uint64_t gpa,void *out,size_t len){(void)c;return fwm_read_ram(&firmware_vm.memory,gpa,out,len);}
static bool nested_fw_write_ram(void *c,uint64_t gpa,const void *src,size_t len){(void)c;return fwm_write_ram(&firmware_vm.memory,gpa,src,len);}
static bool nested_fw_other_owns(void *c,uint64_t page){
 (void)c;
 const struct nvmx *cur=&firmware_vm.nested_current->vmcs;
 for(unsigned i=0;i<FW_CPU_COUNT;i++){
  const struct nvmx *o=&firmware_vm.nested[i].vmcs;
  if(o!=cur&&o->root&&(page==o->on_region||(o->active&&page==o->current)||
     vmx_nested_find_parked(firmware_vm.nested[i].parked_vmcs,NESTED_PARKED_VMCS,page)))return true;
 }
 return false;
}
static void nested_fw_drop_cpu(void *c){(void)c;nested_drop_cpu();}
static void nested_fw_drop_ept(void *c){(void)c;nested_drop_ept();}
static bool nested_fw_run_entry(void *c){(void)c;return nested_run_entry();}
static bool nested_fw_reflect_host(void *c){(void)c;return nested_reflect_host();}
static struct vmx_nested_insn_io nested_fw_io(void){
 struct nested_l1_context *ctx=firmware_vm.nested_current;
 return (struct vmx_nested_insn_io){
  .ctx=&firmware_vm,.vmcs=&ctx->vmcs,.parked_vmcs=ctx->parked_vmcs,.parked_count=NESTED_PARKED_VMCS,
  .last_field=&ctx->last_field,.vmx_ops_counter=&ctx->irq0_cost.vmx_ops,.caps=nested_fw_caps(),
  .l1_vmxe_active=(ctx->l1_mode->cr4&0x2000)!=0,.l1_ia32e=ctx->l1_mode->ia32e,
  .l1_pic_active=firmware_vm.bsp.legacy_pic.active,
  .vmcs_read=nested_fw_vmcs_rd,.vmcs_write=nested_fw_vmcs_wr,.gpr_read=nested_fw_gpr_rd,.gpr_write=nested_fw_gpr_wr,
  .cs_identity=nested_fw_cs_id,.fetch_insn=nested_fw_fetch,.translate_gva=nested_fw_xlat,
  .ram_range=nested_fw_ram_range,.read_ram=nested_fw_read_ram,.write_ram=nested_fw_write_ram,
  .other_cpu_owns_region=nested_fw_other_owns,.drop_cpu=nested_fw_drop_cpu,.drop_ept=nested_fw_drop_ept,
  .run_entry=nested_fw_run_entry,.reflect_host=nested_fw_reflect_host,
 };
}
static bool nested_msr_supported(uint32_t id){return vmx_nested_msr_supported(id);}
static bool nested_read_msr(uint64_t g[15],uint64_t rip,unsigned len){
 uint32_t id=g[2];uint64_t value=0;
 if(len!=2)return false;
 if(!firmware_vm.nested_ops.handle_msr||
    firmware_vm.nested_ops.handle_msr(firmware_vm.nested_ops.ctx,0,id,false,&value)!=SYLE_NESTED_CONTINUE)
  return false;
 g[0]=(uint32_t)value;g[3]=value>>32;
 return wr(0x681e,rip+len);
}
static void nested_drop_all(bool keep_suspended){
 if(!firmware_vm.nested_enabled)return;
 for(unsigned i=0;i<FW_CPU_COUNT;i++){
  firmware_vm.nested_current=&firmware_vm.nested[i];
  if(keep_suspended&&firmware_vm.nested_current->entry.suspended)continue;
  nested_drop_cpu();nested_drop_ept();
 }
 firmware_vm.nested_current=firmware_vm.nested;
}
static enum syle_nested_status nested_fw_handle_insn(void *ctx,uint32_t cpu_id,uint32_t reason,uint64_t rip,
                                                     uint32_t insn_len,uint64_t qualification,uint64_t rflags){
 (void)ctx;(void)cpu_id;
 const struct vmx_nested_insn_io io=nested_fw_io();
 return vmx_nested_execute_root_insn(&io,reason,rip,insn_len,qualification,rflags)?SYLE_NESTED_CONTINUE:SYLE_NESTED_FAULT;
}
static enum syle_nested_status nested_fw_handle_msr(void *ctx,uint32_t cpu_id,uint32_t msr,bool write,uint64_t *value){
 (void)ctx;(void)cpu_id;
 if(write||!value)return SYLE_NESTED_FAULT;
 const struct vmx_nested_insn_io io=nested_fw_io();
 return vmx_nested_read_msr_value(&io,msr,value)?SYLE_NESTED_CONTINUE:SYLE_NESTED_FAULT;
}
#ifdef SYLE_GUEST_SMP
static enum syle_nested_status nested_fw_enter_l2_slice(void *ctx,uint32_t cpu_id,uint64_t budget,uint64_t *consumed){
 (void)ctx;(void)cpu_id;(void)budget;
 if(!nested_resume_slice())return SYLE_NESTED_FAULT;
 if(consumed)*consumed=1;
 return SYLE_NESTED_CONTINUE;
}
#endif
static bool nested_fw_quiesce(void *ctx){(void)ctx;nested_drop_all(true);return true;}
static bool nested_fw_release(void *ctx){(void)ctx;nested_drop_all(false);return true;}
static bool nested_firmware_bind_ops(struct vmx_nested_engine *engine,struct syle_nested_ops *ops){
 const struct vmx_nested_host_hooks hooks={
  .ctx=&firmware_vm,.handle_insn=nested_fw_handle_insn,.handle_msr=nested_fw_handle_msr,
#ifdef SYLE_GUEST_SMP
  .enter_l2_slice=nested_fw_enter_l2_slice,
#endif
  .quiesce=nested_fw_quiesce,.release=nested_fw_release,
 };
 return vmx_nested_engine_bind(engine,&hooks,ops);
}

#endif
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
#include "../../hvpp/boot/hpet_runtime.h"
static size_t fw_dev_mov_fetch(void *c,uint64_t rip,uint8_t bytes[15]){return fmm_fetch((const struct fmm_memory*)c,rip,bytes);}
static bool fw_dev_mov_validate(void *c,uint64_t va,unsigned w,bool wr_op,uint32_t r,uint64_t q,uint64_t gla,uint64_t gpa,uint32_t vec,uint64_t base){
 return fmm_device_access((const struct fmm_memory*)c,va,w,wr_op,r,q,gla,gpa,vec,base);
}
static bool firmware_device_mov(const struct fmm_memory *m,const struct fat_exit *e,
                              const uint64_t *g,struct guest_mmio_mov *mov,uint64_t base,
                              unsigned max_width){
 struct syle_device_mov_exit ex={e->rip,e->rsp,e->linear,e->physical,e->qualification,e->blocking,e->pending_debug,e->dr7,e->ds_base,e->es_base,e->ss_base,e->reason,e->entry_event,e->vectoring};
 struct syle_device_mov_io io={(void*)m,fw_dev_mov_fetch,fw_dev_mov_validate};
 return syle_device_mov_decode_and_validate(host_pool.bsp.host.vmcs.page!=0,&ex,g,mov,base,max_width,&io);
}
#ifdef SYLE_WINDOWS_GUEST
#include "../../hvpp/boot/guest_irq_runtime.h"
#include "../../hvpp/vm/devices/ioapic.h"
#include "../arch/x86/vmx/tpr_shadow.h"
#include "../arch/x86/vmx/paging_controls.h"
/* The dispatcher serializes MMIO and IRQ changes while the vCPUs are stopped. */
#ifdef SYLE_HOST_PARALLEL
static _Alignas(4096) uint8_t win_msr_bitmap[4096];
static bool win_bitmap_ready;
#endif
static bool win_irq_active(void){return firmware_vm.interrupts.active;}
/* VMX updates the priority byte on MOV CR8. MMIO accesses still exit
 * and use the same value. Interrupt selection and EOI stay in software. */
/* Run guest paging operations locally when the VMX controls permit. */
static uint64_t win_native_paging_controls(void){
 uint64_t native=(1u<<9)|(1u<<16);
#ifdef SYLE_HOST_PARALLEL
 native|=1u<<15;
#endif
 return native;
}
static bool win_paging_read(void *ctx,uint32_t field,uint64_t *value){(void)ctx;return rd(field,value);}
static bool win_enable_paging(bool *enabled){
 return vmx_enable_paging(enabled,host_pool.bsp.host.caps.cr4_fixed0,host_pool.bsp.host.caps.cr4_fixed1,
  host_pool.bsp.host.caps.primary,win_native_paging_controls(),0,win_paging_read,irq_write);
}
/* Import PGE without exposing VMXE. Admit the current page-table root
 * before any host software uses it to walk guest memory. */
#ifdef SYLE_HOST_PARALLEL
static bool win_ram_page_ok(void *ctx,uint64_t page){(void)ctx;return fwm_ram_range(page,4096);}
#endif
static bool win_sync_paging(struct cpu_control_state *current){
#ifdef SYLE_HOST_PARALLEL
 return syle_girq_sync_paging(&current->cr3,&current->cr4,true,0,win_paging_read,win_ram_page_ok);
#else
 return syle_girq_sync_paging(0,&current->cr4,false,0,win_paging_read,0);
#endif
}
static uint64_t win_primary_controls(uint64_t planned){
 bool msr=false;
#ifdef SYLE_HOST_PARALLEL
 msr=win_bitmap_ready;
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
  multiplier,host_pool.reference_clock.vmx_offset,firmware_vm.tsc.origin,sequence,verified,0,win_paging_read,irq_write);
}
static uint64_t win_tpr_allocate(void *ctx){(void)ctx;return pmm_alloc_page();}
static uint8_t *win_tpr_map(void *ctx,uint64_t page){(void)ctx;return paging_phys_to_virt(page);}
static bool win_tpr_read(void *ctx,uint32_t field,uint64_t *value){(void)ctx;return rd(field,value);}
static bool win_tpr_bind(struct vcpu_tpr_shadow *tpr,uint8_t priority){
 const struct vmx_tpr_ops ops={0,win_tpr_allocate,win_tpr_map,win_tpr_read,irq_write};
 return vmx_tpr_bind(tpr,host_pool.bsp.host.caps.primary,priority,&ops);
}
#ifdef SYLE_HOST_PARALLEL
#include "../../hvpp/hv/msr_list.h"
/* firmware_msr_list_begin */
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
 return id<FW_CPU_COUNT&&syle_msr_list_bind(&win_lists[id],&ops);
}
static enum lvs_result win_switch_run(unsigned id,struct lvs_state *s,const struct lvs_ops *o){
 if(id>=FW_CPU_COUNT)return LVS_BAD_STATE;
 if(!win_lists[id].active)return syle_hvcpu_run_raw(s,o);
 return syle_hvcpu_run_list(s,o,win_lists[id].active,&win_lists[id].slice,win_slice);
}
/* firmware_msr_list_end */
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
 struct firmware_vm *vm=context;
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
 struct firmware_vm *vm=context;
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
 return syle_girq_ioapic_enqueue(&vm->devices.state->ioapic,vector,count,smp,vm,win_girq_apic,win_girq_on_bsp);
}
static void win_irq_reset(void){
 firmware_vm.interrupts=(__typeof__(firmware_vm.interrupts)){0};
 firmware_vm.bsp.native_paging=false;
 firmware_vm.bsp.tpr=(struct vcpu_tpr_shadow){0};
 firmware_vm.devices.state->ioapic=(struct routed_ioapic_state){
#ifdef SYLE_GUEST_SMP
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
#include "../../include/syle/host_i8042.h"
static uint8_t win_ps2_in(uint16_t port){
 return port==0x64?host_i8042_status():host_i8042_read_data();
}
static bool win_ps2_out(uint16_t port,uint8_t value){
 if(port==0x64)return host_i8042_write_command(value);
 return host_i8042_write_data(value);
}
#include "../../include/syle/host_pointer.h"
#include "../../hvpp/vm/devices/ps2_controller.h"
/* firmware_ps2_begin */
static void win_ps2_reset(void){ps2_controller_reset(&firmware_vm.devices.state->ps2);}
static uint8_t ps2_read_host(void *ctx,uint16_t port){(void)ctx;return win_ps2_in(port);}
static bool ps2_write_host(void *ctx,uint16_t port,uint8_t value){(void)ctx;return win_ps2_out(port,value);}
static bool ps2_pointer_present(void *ctx){(void)ctx;return host_pointer_present();}
static bool ps2_pointer_read(void *ctx,struct ps2_motion *motion){
 (void)ctx;struct host_pointer_sample sample;
 if(!host_pointer_read(&sample))return false;
 *motion=(struct ps2_motion){sample.buttons,sample.dx,-(int)sample.dy};return true;
}
static bool ps2_clear_irqs(void *ctx){
 (void)ctx;return !firmware_vm.interrupts.active||(firmware_irq_line(&firmware_vm,1,false)&&firmware_irq_line(&firmware_vm,12,false));
}
static const struct ps2_controller_ops ps2_ops={0,ps2_read_host,ps2_write_host,ps2_pointer_present,ps2_pointer_read,ps2_clear_irqs};
static bool win_ps2_poll(void){
 bool observe=false;
#ifdef SYLE_BOOT_PERF
 observe=true;
#endif
 uint8_t levels;
 if(!ps2_controller_poll(&firmware_vm.devices.state->ps2,&ps2_ops,firmware_vm.bsp.firmware_apic.reference,
                         10000,observe,&levels))return true;
 for(unsigned device=0;device<2;device++){
  unsigned pin=device?12:1;
  bool ready=(levels&(1u<<device))&&!(firmware_vm.devices.state->ioapic.io.pins[pin].low&0x10000);
  if(!firmware_irq_line(&firmware_vm,pin,ready))return false;
 }
 return true;
}
static bool win_ps2_io(uint64_t *g,uint64_t ip,uint64_t q,unsigned len){
 unsigned port=q>>16;uint8_t value=g[0];
 if((port!=0x60&&port!=0x64)||(q&0xffb7)||!len||len>3||ip>UINT64_MAX-len)return false;
 bool observe=false;
#ifdef SYLE_BOOT_PERF
 observe=true;
#endif
 if(!ps2_controller_access(&firmware_vm.devices.state->ps2,&ps2_ops,port,(q&8)!=0,&value,
                           firmware_vm.bsp.firmware_apic.reference,observe))return false;
 if(q&8)g[0]=(g[0]&~UINT64_C(255))|value;
 return wr(0x681e,ip+len);
}
/* firmware_ps2_end */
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
#ifdef SYLE_HOST_PARALLEL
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
static void win_girq_timer(void *ctx,uint8_t vector){
 (void)ctx;(void)vector;perf_queue("lapic_timer",vector,0);
}
static bool win_bsp_lapic_register(unsigned off,bool write,uint32_t *value){
 uint64_t now;
 if(!win_lapic_time(&now))return false;
 return syle_girq_bsp_lapic_register(&firmware_vm.bsp.lapic,&firmware_vm.devices.state->ioapic,
  firmware_vm.bsp.tpr.value,&firmware_vm.interrupts.eois,now,off,write,value,0,win_girq_timer,win_girq_priority);
}
static bool win_ioapic_register(unsigned off,bool write,uint32_t *value){
 return syle_girq_ioapic_register(&firmware_vm.devices.state->ioapic,off,write,value);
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
#ifdef SYLE_GUEST_SMP
static bool win_nmi_before(struct firmware_vcpu_execution *execution,unsigned *injected){
 return syle_girq_nmi_before(&execution->event_commit,&execution->lapic,injected,0,win_paging_read,pic_write);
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
static bool win_girq_lines(void *ctx){
 (void)ctx;
 return firmware_irq_line(&firmware_vm,4,linux_uart_irq_level(&firmware_vm.devices.state->legacy.uart.uart))&&
  firmware_irq_line(&firmware_vm,9,firmware_vm.devices.state->pci.pm.sci_enabled&&
   firmware_vm.devices.state->pci.pm.timer_irq_enabled&&firmware_vm.devices.state->pci.pm.timer_status);
}
static bool win_girq_poll_timer(void *ctx){
 (void)ctx;uint64_t now;return win_lapic_time(&now)&&win_bsp_timer_poll(now);
}
static bool win_girq_threshold(void *ctx){(void)ctx;return win_tpr_threshold();}
static void win_girq_staged(void *ctx,uint8_t vector){(void)ctx;(void)vector;perf_irq_event("staged",vector,0,0);}
static bool win_irq_before(unsigned *injected){
 const struct syle_girq_before_ops ops={
  .bsp_apic=&firmware_vm.bsp.lapic,.bsp_commit=&firmware_vm.bsp.event_commit,
  .staged_counter=&firmware_vm.interrupts.staged,.pmi_flag=&firmware_vm.bsp.native.pmu.pmi,
#ifdef SYLE_FIRMWARE_PERSISTENT
  .deliver_pci_pt=win_girq_pci,
#endif
  .on_pmu_queue=win_girq_pmu,.poll_ps2=win_girq_ps2,.update_uart_and_sci=win_girq_lines,
  .poll_bsp_timer=win_girq_poll_timer,.update_tpr_threshold=win_girq_threshold,
  .vmread=win_paging_read,.vmwrite=pic_write,.on_staged=win_girq_staged,
 };
 return syle_girq_before(&ops,injected);
}
struct firmware_hpet_route {
 struct ioapic *ioapic;
 struct pic_master_04 *pic;
 struct hpet_delivery *delivery;
};
static bool fw_hpet_ioapic_irq(void *c,unsigned pin,bool high){return ioapic_set_irq(((struct firmware_hpet_route*)c)->ioapic,pin,high);}
static bool fw_hpet_pic_pulse3(void *c){struct pic_master_04 *p=((struct firmware_hpet_route*)c)->pic;return pm04_pulse3(p,p->domain);}
static bool firmware_hpet_pulse(void *context){
 struct firmware_hpet_route *route=context;
 struct syle_hpet_pulse_io io={route,fw_hpet_ioapic_irq,fw_hpet_pic_pulse3};
 return syle_hpet_pulse(route->delivery,&io);
}
static bool firmware_hpet_tick(struct firmware_vm *vm,uint64_t now){
 if(vm->devices.state->hpet_access.busy||vm->devices.state->hpet_access.failed){
  vm->devices.state->hpet_access.failed=true;return false;
 }
 struct firmware_hpet_route route={&vm->devices.state->ioapic.io,&vm->devices.state->legacy.master,
                                   &vm->devices.state->hpet_delivery};
 return hpet_poll_deliver(&vm->devices.state->hpet,&vm->devices.state->hpet_delivery,
                          now,&route,firmware_hpet_pulse);
}
#endif
static bool firmware_hpet_access(struct firmware_vm *vm,unsigned off,unsigned width,bool write,uint64_t value,
                                 void *context,bool (*commit)(void*,uint64_t)){
 if(vm->devices.state->hpet_access.busy||vm->devices.state->hpet_access.failed){
  vm->devices.state->hpet_access.failed=true;return false;
 }
#ifdef SYLE_WINDOWS_GUEST
 win_profile_hpet=true;
#endif
 if((width!=4&&width!=8)||(off&(width-1))||off>4096-width)return false;
 struct lhc_sample sample;
 if(!clock_source.sample(clock_source.ctx,&sample)||sample.epoch!=vm->bsp.firmware_apic.epoch||
    sample.cpu!=clock_source.properties.cpu||sample.tsc<vm->bsp.firmware_apic.reference||
    sample.tsc-vm->bsp.firmware_apic.reference>clock_source.max_gap)return false;
#ifdef SYLE_WINDOWS_GUEST
 if(!firmware_hpet_tick(vm,sample.tsc))return false;
#endif
 return hpet_access_commit(&vm->devices.state->hpet,&vm->devices.state->hpet_access,
                           sample.tsc,off,width,write,value,context,commit);
}
static bool fw_hpet_wr(void *c,uint32_t field,uint64_t value){(void)c;return wr(field,value);}
static bool firmware_hpet_mmio(const struct fmm_memory *m,const struct fat_exit *e,uint64_t g[15]){
 struct guest_mmio_mov mov;
 if(!firmware_device_mov(m,e,g,&mov,0xfed00000,8))return false;
 struct syle_hpet_native_commit context={&mov,e->rflags,e->blocking,g,&firmware_vm.devices.state->hpet_access,NULL,fw_hpet_wr};
 const unsigned off=(unsigned)(e->physical-0xfed00000);
 if(off<0x400){
  struct lhc_sample sample;
  if(!clock_source.sample(clock_source.ctx,&sample)||sample.epoch!=firmware_vm.bsp.firmware_apic.epoch||
     sample.cpu!=clock_source.properties.cpu||sample.tsc<firmware_vm.bsp.firmware_apic.reference||
     sample.tsc-firmware_vm.bsp.firmware_apic.reference>clock_source.max_gap)return false;
#ifdef SYLE_WINDOWS_GUEST
  win_profile_hpet=true;
  if(!firmware_hpet_tick(&firmware_vm,sample.tsc))return false;
#endif
  uint64_t io_val=mov.store_value;
  return syle_vm_ctx_handle_mmio(firmware_vm.vm_handle,0,e->physical,
                                 mov.width,mov.write,&io_val,sample.tsc,
                                 &context,syle_hpet_commit_native);
 }
 return firmware_hpet_access(&firmware_vm,off,mov.width,mov.write,mov.store_value,
                             &context,syle_hpet_commit_native);
}
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
#include "../../hvpp/hv/pci_pt_access.h"
static struct syle_pci_pt_failure pci_pt_failure;
static bool firmware_pci_pt_validate(void *ctx,const struct fmm_memory *m,uint64_t linear,unsigned width,bool write,const struct fat_exit *e,uint64_t page){
 (void)ctx;
#ifdef SYLE_WINDOWS_GUEST
 return fmm_device_access(m,linear,width,write,e->reason,e->qualification,e->linear,e->physical,e->vectoring,page);
#else
 return fmm_validate(m,linear,width,write,e->reason,e->qualification,e->linear,e->physical,e->vectoring,page,4096);
#endif
}
#ifdef SYLE_WINDOWS_GUEST
static bool firmware_pci_pt_prepare_ram(void *ctx,const struct fmm_memory *m,uint64_t va,unsigned width,bool write,uint8_t **out){(void)ctx;return fmm_prepare_ram_operand(m,va,width,write,out);}
#endif
static bool firmware_pci_pt_device_access(void *ctx,uint64_t a,unsigned w,bool io,bool wr,uint64_t *v){(void)ctx;return pci_pt_access(a,w,io,wr,v);}
static size_t firmware_pci_pt_io_fetch(void *ctx,uint64_t rip,uint8_t b[15]){(void)ctx;return io_instruction_fetch(rip,b);}
static void firmware_pci_pt_log_text(void *ctx,const char *t){(void)ctx;log_text(t);}
static void firmware_pci_pt_log_hex(void *ctx,uint64_t v){(void)ctx;log_hex(v);}
static void firmware_pci_pt_on_fail(void *ctx){(void)ctx;console_sample_quiet=false;observation_deferred=false;}
static struct syle_pci_pt_access_io firmware_pci_pt_io(void){
 return (struct syle_pci_pt_access_io){0,
#ifdef SYLE_WINDOWS_GUEST
  WIN_PHYS_PAGE_MASK,true,firmware_pci_pt_validate,firmware_pci_pt_prepare_ram,
#else
  0,false,firmware_pci_pt_validate,0,
#endif
  firmware_pci_pt_device_access,pic_write,firmware_pci_pt_io_fetch,firmware_pci_pt_log_text,firmware_pci_pt_log_hex,firmware_pci_pt_on_fail};
}
#ifdef SYLE_WINDOWS_GUEST
static void pci_pt_failure_tail(void){struct syle_pci_pt_access_io io=firmware_pci_pt_io();syle_pci_pt_failure_tail(&pci_pt_failure,&io);}
#endif
static bool pci_pt_mmio_failed(unsigned stage,const struct fmm_memory *m,const struct fat_exit *e){struct syle_pci_pt_access_io io=firmware_pci_pt_io();return syle_pci_pt_mmio_failed(&pci_pt_failure,stage,m,e,&io);}
static bool pci_pt_cpu_mmio(const struct fmm_memory *m,const struct fat_exit *e,uint64_t g[15],unsigned cpu){struct syle_pci_pt_access_io io=firmware_pci_pt_io();return syle_pci_pt_cpu_mmio(&pci_pt_failure,m,e,g,cpu,&io);}
static bool pci_pt_cpu_io(uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){struct syle_pci_pt_access_io io=firmware_pci_pt_io();return syle_pci_pt_cpu_io(g,rip,q,len,&io);}
#endif
#ifdef SYLE_GUEST_SMP
#ifdef SYLE_HOST_PARALLEL
/* Snapshot these exit fields on the VMCS owner before returning the
 * mailbox response. The coordinator can decode MMIO in one round trip. */
static const uint32_t fmp_exit_fields[]={
 0x4402,0x6400,0x681e,0x440c,0x4408,0x4016,0x6820,0x4824,0x6822,0x681a,
 0x2400,0x640a,0x681c,0x680c,0x6806,0x680a,0x6800,0x6802,0x6804,0x2806,
 0x6808,0x4816,0x0802,0x401e,0x4002,0x201a
};
#define FMP_COMMON_EXIT_FIELDS 10
_Static_assert(sizeof fmp_exit_fields/sizeof fmp_exit_fields[0]==FMP_EXIT_FIELD_COUNT,"AP exit snapshot capacity");
#endif
/* APs start on guest SIPI. Each has its own VMCS and LAPIC. */
_Static_assert(FW_CPU_CAPACITY>1 && FW_CPU_CAPACITY<=FFC_MAX_CPUS,"L1 CPU capacity");

/* The BSP coordinator selects the AP whose exit it is servicing. */
#define firmware_ap firmware_vm.aps[firmware_vm.selected_ap-1]

#ifdef SYLE_TRACE_L1_LATENCY
#include "../../hvpp/boot/l1_latency_monitor.h"
static struct l1_latency l1_latency[FW_CPU_CAPACITY];
static void l1_latency_slot(unsigned id,bool entering,bool runnable,uint64_t now){
 syle_l1_latency_slot(&l1_latency[id],entering,runnable,now);
}
static bool l1_latency_cpuid(unsigned id,uint32_t leaf,uint32_t sub,struct fcp_result *r){
 if(leaf!=SYLE_L1_LATENCY_CPUID||(sub!=1&&sub!=2)||!firmware_vm.smp.handoff)return false;
 struct lhc_sample sample;
 if(!clock_source.sample(clock_source.ctx,&sample))return false;
 struct syle_l1_latency_cpuid_regs out;
 if(!syle_l1_latency_cpuid(&l1_latency[id],id,leaf,sub,true,sample.tsc,&out))return false;
 *r=(struct fcp_result){.a=out.a,.b=out.b,.c=out.c,.d=out.d};
 return true;
}
#endif
#ifdef SYLE_HOST_PARALLEL
#undef log_text
#undef log_hex
#include "../../hvpp/boot/host_parallel.h"
#include "../../include/syle/boot.h"
#include "../../include/syle/host_ap.h"
#include "../../include/syle/host_smp_boot.h"

static unsigned fmp_owner(unsigned id){return id%host_pool.count;}
static const char *fmp_fail_reason="FIRMWARE MANAGEMENT HOST AP UNAVAILABLE";
const char *firmware_managed_host_error(void){return fmp_fail_reason;}
static uint32_t fmp_lapic_id(void){return host_apic_id(&host_pool.apic);}
static void fmp_lapic_eoi(void){host_apic_eoi(&host_pool.apic);}
static bool fmp_send_ipi(uint32_t target,uint32_t command){return host_apic_send(&host_pool.apic,target,command);}

static uint64_t fmp_tsc(void){
 uint32_t low,high;
 __asm__ volatile("lfence;rdtsc;lfence":"=a"(low),"=d"(high)::"memory");
 return ((uint64_t)high<<32)|low;
}
#ifdef SYLE_WINDOWS_GUEST
/* All intervals use one owner's TSC. AP execution overlaps BSP execution
 * and mailbox wait, so their totals are intentionally reported separately. */
static struct {
 _Alignas(64) uint64_t runs,prepare,guest,restore;
} win_round[FW_CPU_CAPACITY];
static struct {uint64_t calls,ticks;} win_wait[FMP_RUN+1];
#ifdef SYLE_TRACE_E1_CR8
/* Opt-in BSP-only diagnostic. Step native instructions so the hardware
 * performs MOV CR8 and updates the virtual APIC page exactly as usual. */
static struct {
 bool active,high_halt_reported;
 unsigned sequence,steps,count,lost,calls,entry_tpr,reported_classes;
 struct {uint64_t ip,target;} last_calls[16];
 uint64_t interrupted_ip,interrupted_sp,handler_ip,iret_ip;
 struct {uint64_t ip,value; unsigned before,after;} writes[128];
} e1_trace;

static void e1_report(const char *boundary,uint64_t ip,uint64_t sp){
 log_text("PERF.E1 boundary=");log_text(boundary);
 log_text(" sequence=");log_hex(e1_trace.sequence);
 log_text(" entry_tpr=");log_hex(e1_trace.entry_tpr);
 log_text(" interrupted_ip=");log_hex(e1_trace.interrupted_ip);
 log_text(" handler_ip=");log_hex(e1_trace.handler_ip);
 log_text(" iret_ip=");log_hex(e1_trace.iret_ip);
 log_text(" interrupted_sp=");log_hex(e1_trace.interrupted_sp);
 log_text(" ip=");log_hex(ip);log_text(" sp=");log_hex(sp);
 log_text(" tpr=");log_hex(*firmware_vm.bsp.tpr.value);
 log_text(" steps=");log_hex(e1_trace.steps);
 log_text(" lost=");log_hex(e1_trace.lost);log_text("\n");
 if(boundary[0]=='h'){
  unsigned first=e1_trace.calls>16?e1_trace.calls-16:0;
  for(unsigned i=first;i<e1_trace.calls;i++){
   log_text("PERF.E1_CALL ip=");log_hex(e1_trace.last_calls[i%16].ip);
   log_text(" target=");log_hex(e1_trace.last_calls[i%16].target);log_text("\n");
  }
 }
 for(unsigned i=0;i<e1_trace.count;i++){
  log_text("PERF.E1_CR8 rip=");log_hex(e1_trace.writes[i].ip);
  log_text(" value=");log_hex(e1_trace.writes[i].value);
  log_text(" before=");log_hex(e1_trace.writes[i].before);
  log_text(" readback=");log_hex(e1_trace.writes[i].after);log_text("\n");
 }
}

static enum lvs_result e1_run(struct lvs_state *s,const struct lvs_ops *o){
 uint64_t entry,primary,ip,sp;
 if(!rd(0x4016,&entry))return LVS_BAD_STATE;
 bool start=entry==UINT64_C(0x800000e1)&&firmware_vm.bsp.tpr.value;
 if(!start&&!e1_trace.active)return win_switch_run(0,s,o);
 if(!rd(0x681e,&ip)||!rd(0x681c,&sp)||!rd(0x4002,&primary)||
    !(host_pool.bsp.host.caps.primary&(UINT64_C(1)<<59))||(primary&(1u<<27)))return LVS_BAD_STATE;
 if(start){
  if(e1_trace.active)e1_report("superseded",ip,sp);
  e1_trace.active=true;e1_trace.sequence++;e1_trace.count=0;e1_trace.calls=0;e1_trace.high_halt_reported=false;
  e1_trace.entry_tpr=*firmware_vm.bsp.tpr.value;
  e1_trace.handler_ip=e1_trace.iret_ip=0;
  e1_trace.steps=e1_trace.lost=0;e1_trace.interrupted_ip=ip;e1_trace.interrupted_sp=sp;
 }
 if(!wr(0x4002,primary|(1u<<27)))return LVS_BAD_STATE;
 enum lvs_result result=LVS_BAD_STATE;
 /* Yield periodically so APs and virtual time continue to progress. */
 for(unsigned burst=0;burst<32;burst++){
  uint8_t bytes[15]={0};
  unsigned n=entry?0:io_instruction_fetch(ip,bytes);
  bool mov=n>=4&&(bytes[0]&0xf4)==0x44&&bytes[1]==0x0f&&bytes[2]==0x22&&
           (bytes[3]&0xf8)==0xc0;
  bool iret=n&&(bytes[0]==0xcf||(n>=2&&bytes[0]==0x48&&bytes[1]==0xcf));
  uint64_t value=0,next=0,next_sp=0,reason;
  unsigned before=*firmware_vm.bsp.tpr.value;
  if(!entry&&!n)e1_trace.lost++;
  if(mov&&!vcpu_reg_read(firmware_vm.bsp.native.gpr,(bytes[3]&7)|((bytes[0]&1)<<3),&value)){result=LVS_BAD_STATE;break;}
  result=win_switch_run(0,s,o);
  if(result!=LVS_EXIT||firmware_vm.bsp.native.entry_status!=1)break;
  if(!rd(0x4402,&reason)||!rd(0x681e,&next)||!rd(0x681c,&next_sp)){result=LVS_BAD_STATE;break;}
  e1_trace.steps++;
  if(start&&entry&&reason==37)e1_trace.handler_ip=next;
  if(n>=5&&bytes[0]==0xe8&&reason==37){
   unsigned slot=e1_trace.calls++%16;
   e1_trace.last_calls[slot].ip=ip;e1_trace.last_calls[slot].target=next;
  }
  if(mov&&next==ip+4){
   if(e1_trace.count<128){
    unsigned i=e1_trace.count++;
    e1_trace.writes[i].ip=ip;e1_trace.writes[i].value=value;
    e1_trace.writes[i].before=before;e1_trace.writes[i].after=*firmware_vm.bsp.tpr.value;
   }else e1_trace.lost++;
  }
  if(iret&&next==e1_trace.interrupted_ip&&next_sp==e1_trace.interrupted_sp){
   e1_trace.iret_ip=ip;
   unsigned class_bit=1u<<(e1_trace.entry_tpr>>4);
   if(!(e1_trace.reported_classes&class_bit)||*firmware_vm.bsp.tpr.value!=e1_trace.entry_tpr){
    e1_report("iret",next,next_sp);
    e1_trace.reported_classes|=class_bit;
   }
   e1_trace.active=false;
  }else if(reason==12&&*firmware_vm.bsp.tpr.value>=0xe0&&!e1_trace.high_halt_reported){
   e1_report("hlt_before_return",next,next_sp);e1_trace.high_halt_reported=true;
  }
  if(reason!=37||entry||!e1_trace.active||burst==31)break;
  ip=next;firmware_vm.bsp.native.resume=1;firmware_vm.bsp.native.entry_status=UINT32_MAX;
 }
 if(!wr(0x4002,primary))return LVS_BAD_STATE;
 return result;
}
#endif
static enum lvs_result win_run_backend(void *context,struct lvs_state *s,const struct lvs_ops *o){
 unsigned id=(unsigned)(uintptr_t)context;
 struct lvn_context *cpu=o->ctx;
 uint64_t start=fmp_tsc();
#ifdef SYLE_TRACE_E1_CR8
 enum lvs_result result=id?win_switch_run(id,s,o):e1_run(s,o);
#else
 enum lvs_result result=win_switch_run(id,s,o);
#endif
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
static enum lvs_result win_run(unsigned id,struct lvs_state *s,const struct lvs_ops *o){
 return firmware_run_cpu(id,fmp_owner(id),s,o,win_run_backend,(void*)(uintptr_t)id);
}
#define FMP_RUN_STATE(id,s,o) win_run(id,s,o)
#else
#define FMP_RUN_STATE(id,s,o) firmware_run_cpu(id,fmp_owner(id),s,o,0,0)
#endif
static bool fmp_acquire_ap(struct fmp_cpu *ap){
 uint64_t cr0,cr4,low,high;
 if(!firmware_cpu_reset_closed(&ap->session)||
    !lvb_bind_owned(&ap->session.backend,&memory_ops,&ap->session.ops,true)||
    ap->session.backend.apic_id!=ap->ap_id||!lvb_is_owner(&ap->session.backend)||
    !ap->session.ops.read_msr(ap->session.ops.context,0x488,&low)||
    !ap->session.ops.read_msr(ap->session.ops.context,0x489,&high))return false;
 __asm__ volatile("mov %%cr4,%0":"=r"(ap->session.control.cr4));
 cr4=ap->session.control.cr4|0x2000;
 if((cr4&low)!=low||(cr4&~high)||(ap->session.control.cr4&0x2000))return false;
 __asm__ volatile("mov %0,%%cr4"::"r"(cr4):"memory");
 ap->session.control.vmxe_changed=true;
 if(!lvh_open_cpu(&ap->session.host,&ap->session.ops))return false;
 __asm__ volatile("mov %%cr0,%0":"=r"(cr0));
 const struct lvp_caps *bsp=&host_pool.bsp.host.caps,*caps=&ap->session.host.caps;
 return cr0==ap->session.host.host.cr0&&ap->session.host.basic==host_pool.bsp.host.basic&&
        caps->pin==bsp->pin&&caps->primary==bsp->primary&&caps->secondary==bsp->secondary&&
        caps->entry==bsp->entry&&caps->exit==bsp->exit&&caps->ept==bsp->ept&&
        caps->cr0_fixed0==bsp->cr0_fixed0&&caps->cr0_fixed1==bsp->cr0_fixed1&&
        caps->cr4_fixed0==bsp->cr4_fixed0&&caps->cr4_fixed1==bsp->cr4_fixed1&&
        caps->physical_bits==bsp->physical_bits&&caps->timer_shift==bsp->timer_shift;
}
static bool fmp_open_ap(struct fmp_cpu *ap){
 if(!lvb_is_owner(&ap->session.backend))return false;
 return fwh_rebind_vmcs(&ap->session.host,&firmware_vm.memory,
                       host_ap_stack_top(ap->cpu),(uintptr_t)fallback);
}
/* Owning AP only, after its Guest/nested VMCS users have been joined and
 * cleared. Release the primary VMCS without VMXOFF or restoring CR4. */
static bool fmp_release_primary(struct fmp_cpu *ap){
 if(!ap->session.backend.bound||!lvb_is_owner(&ap->session.backend)||
    !ap->session.host.cpu.active)return false;
 return lvh_release_vmcs(&ap->session.host);
}
static bool fmp_hp_owner(void *c){return lvb_is_owner(&((struct fmp_cpu*)c)->session.backend);}
static bool fmp_hp_release(void *c){return fmp_release_primary(c);}
static bool fmp_hp_close(void *c){return lvh_close(&((struct fmp_cpu*)c)->session.host);}
static bool fmp_hp_reset(void *c){return firmware_cpu_reset_closed(&((struct fmp_cpu*)c)->session);}
static uint64_t fmp_hp_restore_cr4(void *c,uint64_t saved){
 (void)c;uint64_t cr4;
 __asm__ volatile("mov %1,%%cr4;mov %%cr4,%0":"=r"(cr4):"r"(saved):"memory");
 return cr4;
}
static bool fmp_close_ap(struct fmp_cpu *ap){
 const struct syle_hp_close_ops ops={ap,fmp_hp_owner,fmp_hp_release,fmp_hp_close,fmp_hp_restore_cr4,fmp_hp_reset};
 return syle_hp_close_ap(ap->session.backend.bound,ap->session.host.cpu.active,
  &ap->session.control.vmxe_changed,ap->session.control.cr4,
#ifdef SYLE_RUNTIME_PARALLEL
  &ap->entry_write_count,
#else
  0,
#endif
  &ops);
}
#if defined(SYLE_RUNTIME_PARALLEL) && defined(SYLE_NESTED_VMX)
/* A physical owner can finish register-only KVM accesses without a
 * round trip to the device coordinator. The VMCS12 and register bank
 * belong exclusively to this vCPU until the group is joined. */
static bool fmp_nested_register_burst(struct fmp_cpu *ap,struct firmware_ap_cpu *vcpu,unsigned id){
 struct nested_l1_context *ctx=&firmware_vm.nested[id];
 for(unsigned burst=0;burst<32&&vcpu->execution.native.entry_status==1;burst++){
  if(!firmware_vcpu_events_idle(&vcpu->execution))return false;
  uint64_t reason,info,flags,rip,len,cs,ar,base,block,vector,event;
  if(!lvb_read(&ap->session.backend,0x4402,&reason))return false;
  if(reason!=23&&reason!=25)break;
  if(!lvb_read(&ap->session.backend,0x440e,&info)||!lvb_read(&ap->session.backend,0x6820,&flags))return false;
  unsigned data=(info>>3)&15,field=(info>>28)&15;
  if(!(info&(1u<<10))||(flags&(512|256))||field==4||data==4)break;
  if(!lvb_read(&ap->session.backend,0x0802,&cs)||!lvb_read(&ap->session.backend,0x4816,&ar)||
     !lvb_read(&ap->session.backend,0x6808,&base)||!lvb_read(&ap->session.backend,0x4824,&block)||
     !lvb_read(&ap->session.backend,0x4408,&vector)||!lvb_read(&ap->session.backend,0x4016,&event)||
     !lvb_read(&ap->session.backend,0x440c,&len)||!lvb_read(&ap->session.backend,0x681e,&rip))return false;
  if((cs&3)||(ar&~UINT64_C(1))!=0xa09a||base||block||(vector>>31)||event||
     (len!=3&&len!=4)||rip>UINT64_MAX-len||((rip+len)>>47!=0&&(rip+len)>>47!=0x1ffff))break;
  struct nvmx_request request={.op=reason==23?NVMX_READ:NVMX_WRITE,.flags=flags};
  if(!vcpu_reg_read(vcpu->execution.native.gpr,field,&request.field)||
     !vcpu_reg_read(vcpu->execution.native.gpr,data,&request.value))return false;
  struct nvmx_result result=nvmx_execute(&ctx->vmcs,request);
  if(result.status!=NVMX_SUCCESS&&result.status!=NVMX_FAIL_VALID&&result.status!=NVMX_FAIL_INVALID)
   return false;
  if(result.status==NVMX_SUCCESS&&reason==23&&!vcpu_reg_write(vcpu->execution.native.gpr,data,result.value))return false;
  if(!ap->session.ops.vmwrite(&ap->session.backend,0x6820,result.flags)||
     !ap->session.ops.vmwrite(&ap->session.backend,0x681e,rip+len))return false;
  ctx->last_field=request.field;
  ctx->irq0_cost.vmx_ops++;
  vcpu->entries++;ap->entries++;
  vcpu->execution.native.resume=1;
  if(!fwm_cpp_can_enter(&firmware_vm.memory)||!lvn_enter(&vcpu->execution.native))return false;
 }
 return true;
}

/* Called with this guest's FX/MSR bank installed and host IRQs disabled.
 * Finish the state capture and host restore even after a later entry fails. */
static bool fmp_nested_enter(void *native_context){
 struct firmware_ap_cpu *vcpu=(void*)((char*)native_context-
                                      offsetof(struct firmware_ap_cpu,execution.native));
 unsigned id=(unsigned)(vcpu-firmware_vm.aps)+1;
 struct fmp_cpu *ap=&host_pool.aps[fmp_owner(id)-1];
 if(!fwm_cpp_can_enter(&firmware_vm.memory)||!lvn_enter(native_context))return false;
 ap->register_burst_ok=fmp_nested_register_burst(ap,vcpu,id);
 return true;
}
#endif
static bool fmp_run_ap(struct fmp_cpu *ap){
 if(!ap->session.host.ready||!ap->session.backend.current)return false;

 if(!ap->b||ap->b>=FW_CPU_COUNT||fmp_owner(ap->b)!=ap->id||
    (ap->session.backend.current!=firmware_vm.aps[ap->b-1].page
#ifdef SYLE_NESTED_VMX
     &&(!firmware_vm.nested_enabled||ap->session.backend.current!=firmware_vm.nested[ap->b].cpu.page)
#endif
    ))return false;
 unsigned id=(unsigned)ap->b;
 struct firmware_ap_cpu *vcpu=&firmware_vm.aps[id-1];
#ifdef SYLE_RUNTIME_PARALLEL
 for(unsigned i=0;i<ap->entry_write_count;i++)
  if(!ap->session.ops.vmwrite(ap->session.ops.context,ap->entry_writes[i].field,ap->entry_writes[i].value))return false;
 ap->entry_write_count=0;
#endif
#if defined(SYLE_RUNTIME_PARALLEL) && defined(SYLE_NESTED_VMX)
 if(ap->a!=1&&firmware_vm.nested_enabled&&ap->session.backend.current==vcpu->page&&firmware_vcpu_events_idle(&vcpu->execution)&&
    vcpu->execution.mode.ia32e&&(vcpu->execution.mode.cr4&0x2000)&&firmware_vm.nested[id].vmcs.active){
  struct lvs_ops batch_ops=vcpu->execution.state_ops;
  batch_ops.enter=fmp_nested_enter;
  ap->register_burst_ok=true;
  ap->run=FMP_RUN_STATE(id,&vcpu->execution.state,&batch_ops);
  if(!ap->register_burst_ok)return false;
 }else
#endif
 ap->run=FMP_RUN_STATE(id,&vcpu->execution.state,&vcpu->execution.state_ops);
 ap->run_reason=UINT64_MAX;
#ifdef FMP_EXIT_SNAPSHOT
 vcpu->exit_cached=0;
 if(ap->run==LVS_EXIT&&vcpu->execution.native.entry_status==1){
  if(!lvb_read(&ap->session.backend,0x4402,&ap->run_reason))return false;
  vcpu->exit_fields[0]=ap->run_reason;
  unsigned count=FMP_COMMON_EXIT_FIELDS;
  switch(ap->run_reason){
  case 14:case 29:case 30:case 31:case 32:case 40:case 48:
   count=sizeof fmp_exit_fields/sizeof fmp_exit_fields[0];
   break;
  }
  if(ap->session.backend.current!=vcpu->page)count=0;
  for(unsigned i=1;i<count;i++)
   if(!lvb_read(&ap->session.backend,fmp_exit_fields[i],&vcpu->exit_fields[i]))return false;
  vcpu->exit_cached=count;
 }
#else
 if(ap->a&&ap->run==LVS_EXIT&&!lvb_read(&ap->session.backend,0x4402,&ap->run_reason))return false;
#endif
 uint64_t cr0,cr3,cr4;
 __asm__ volatile("mov %%cr0,%0":"=r"(cr0));
 __asm__ volatile("mov %%cr3,%0":"=r"(cr3));
 __asm__ volatile("mov %%cr4,%0":"=r"(cr4));
 return !vcpu->execution.state.host_dirty&&cr0==ap->session.host.host.cr0&&
        cr3==ap->session.host.host.cr3&&cr4==ap->session.host.host.cr4;
}
static bool fmp_dispatch(struct fmp_cpu *ap){
 switch(ap->op){
#ifdef SYLE_NESTED_VMX
 case FMP_READ_BATCH: case FMP_WRITE_BATCH: {
  struct nested_vmcs_batch *batch=(void*)(uintptr_t)ap->a;
  if(batch->count>LVP_MAX_FIELDS)return false;
  for(unsigned i=0;i<batch->count;i++){
   uint32_t f=batch->entry[i].field;
   if(ap->op==FMP_WRITE_BATCH?!ap->session.ops.vmwrite(ap->session.ops.context,f,batch->entry[i].value):
                              !lvb_read(&ap->session.backend,f,&batch->entry[i].value))return false;
  }
  return true;
 }
#endif
 case FMP_BIND_VCPU: {
  if(!ap->a||ap->a>=FW_CPU_COUNT||fmp_owner(ap->a)!=ap->id)return false;
  struct firmware_ap_cpu *vcpu=&firmware_vm.aps[ap->a-1];
  if(vcpu->page!=ap->b||!ap->session.ops.vmclear(ap->session.ops.context,vcpu->page)||
     !lvb_switch_current(&ap->session.backend,ap->session.backend.current,vcpu->page))return false;
  return lvn_bind_ap(&vcpu->execution.native,&vcpu->execution.state_ops)&&
         fwh_program_reset(&ap->session.host,host_ap_stack_top(ap->cpu),(uintptr_t)fallback);
 }
 case FMP_ACQUIRE:return fmp_acquire_ap(ap);
 case FMP_OPEN:return fmp_open_ap(ap);
 case FMP_CLOSE:return fmp_close_ap(ap);
 case FMP_RELEASE_VMCS:return fmp_release_primary(ap);
 case FMP_READ:return lvb_read(&ap->session.backend,ap->a,&ap->value);
 case FMP_WRITE:return ap->session.ops.vmwrite(ap->session.ops.context,ap->a,ap->b);
 case FMP_SWITCH:return lvb_switch_current(&ap->session.backend,ap->a,ap->b);
 case FMP_CLEAR:return ap->session.ops.vmclear(ap->session.ops.context,ap->a);
 case FMP_SHOOTDOWN:
  if(!lvb_is_owner(&ap->session.backend))return false;
  /* fall through */
 case FMP_INVEPT:return ap->session.ops.invept(ap->session.ops.context,ap->a);
 case FMP_RESET:
  return fwh_program_reset(&ap->session.host,host_ap_stack_top(ap->cpu),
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
 host_ap_set_ipi(fmp_interrupt,ap);
 host_ap_publish_online(ap->cpu);
 uint64_t last=0;
 for(;;){
  uint64_t request=__atomic_load_n(&ap->request,__ATOMIC_ACQUIRE);
  if(request==last){
   if(ap->session.host.cpu.active)__asm__ volatile("pause");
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
 struct host_ap_fault fault;
 if(!host_ap_read_fault(ap->cpu,&fault))return false;
 log_text("FMG.HOST_AP_FAULT vector=");log_hex(fault.vector);
 log_text(" error=");log_hex(fault.error);
 log_text(" rip=");log_hex(fault.rip);
 log_text(" operation=");log_hex(ap->op);log_text("\n");
 return true;
}
bool firmware_managed_host_start(const struct syle_boot_info *boot){
 perf_early_mark("host_cpu_start");
 uint32_t a,b,c,d;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1),"c"(0));
 if(!(c&(1u<<5))||!(d&(1u<<9)))return false;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000000),"c"(0));
 if(a<0x80000001)return false;
 __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000001),"c"(0));
 if((d&0x20100000)!=0x20100000)return false;
 struct host_cpu_topology top;
 enum host_topology_result topology=host_smp_discover(boot,&top);
 if(topology==HOST_TOPOLOGY_APIC_MODE){
  fmp_fail_reason="HOST AP FAIL: APIC_MODE";
  log_text("FMG.HOST_APIC_MODE apic_base=");log_hex(host_apic_base());log_text("\n");return false;
 }
 if(topology!=HOST_TOPOLOGY_OK){
  fmp_fail_reason="HOST AP FAIL: ACPI_MADT_TOPOLOGY";
  log_text("FMG.HOST_APIC_TOPOLOGY_UNAVAILABLE\n");return false;
 }
 host_pool.apic.x2apic=top.x2apic;
 host_pool.bsp_id=top.bsp_id;
 host_pool.apic.registers=(void*)(uintptr_t)top.lapic_base;
#ifdef SYLE_WINDOWS_GUEST
 win_restart_host=boot->restart_host==1;
#endif
 host_pool.count=top.enabled_count>1+HOST_AP_LIMIT?1+HOST_AP_LIMIT:top.enabled_count;
 if(boot->host_cpus && boot->host_cpus<host_pool.count)host_pool.count=boot->host_cpus;
 log_text("FMG.HOST_CPU_COUNT available=");log_hex(top.enabled_count);
 log_text(" requested=");log_hex(boot->host_cpus);
 log_text(" selected=");log_hex(host_pool.count);log_text("\n");
 if(host_pool.count==1){
  if(!host_pool.apic.x2apic)host_pool.apic.registers=paging_map_mmio(top.lapic_base,4096);
  return host_pool.apic.x2apic||host_pool.apic.registers;
 }
 if(!host_smp_trampoline_owned(boot)){
  fmp_fail_reason="HOST AP FAIL: TRAMPOLINE_RANGE";
  log_text("FMG.HOST_TRAMPOLINE_UNAVAILABLE base=");log_hex(boot->ap_trampoline.base);log_text("\n");return false;
 }
 void *contexts[HOST_AP_LIMIT];
 struct host_ap *handles[HOST_AP_LIMIT];
 for(unsigned id=1;id<FMP_HOST_CPUS;id++){
  struct fmp_cpu *ap=&host_pool.aps[id-1];
  ap->id=id;
  ap->ap_id=top.ap_ids[id-1];
  contexts[id-1]=ap;
 }
 if(!host_ap_prepare(boot,&top,fmp_ap,contexts,FMP_HOST_CPUS-1,handles)||
    fmp_lapic_id()!=host_pool.bsp_id){
  fmp_fail_reason="HOST AP FAIL: TRAMPOLINE_SETUP";
  log_text("FMG.HOST_TRAMPOLINE_SETUP_FAILED\n");return false;
 }
 for(unsigned id=1;id<FMP_HOST_CPUS;id++)host_pool.aps[id-1].cpu=handles[id-1];
 log_text("[1/6] SMP: Starting host AP cores...\n");
 for(unsigned id=1;id<FMP_HOST_CPUS;id++){
  struct fmp_cpu *ap=&host_pool.aps[id-1];
  enum host_ap_start_result started=host_ap_start(ap->cpu,&host_pool.apic);
  if(started==HOST_AP_START_SEND||started==HOST_AP_START_INVALID){
   fmp_fail_reason="HOST AP FAIL: INIT_SIPI_SEND";
   log_text("FMG.HOST_START_IPI_FAILED ap=");log_hex(ap->ap_id);log_text("\n");return false;
  }
  if(started!=HOST_AP_STARTED){
   (void)fmp_faulted(ap);
   fmp_fail_reason="HOST AP FAIL: AP_NOT_ONLINE";
   log_text("FMG.HOST_AP_NOT_ONLINE ap=");log_hex(ap->ap_id);log_text("\n");return false;
  }
  log_text("FMG.HOST_CPUS bsp=");log_hex(host_pool.bsp_id);log_text(" ap=");log_hex(ap->ap_id);
  log_text(" l1_cpu=");log_hex(id);log_text("\n");
 }
 perf_early_mark("host_cpus_online");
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
 ap->waking=!ap->session.host.cpu.active;
 bool interrupt=ap->waking||op==FMP_SHOOTDOWN;
 if(interrupt)ap->previous_ipis=ap->host_ipis;
 __atomic_store_n(&ap->request,ap->request+1,__ATOMIC_RELEASE);
 if(interrupt&&!fmp_send_ipi(ap->ap_id,0x40))fatal();
}
struct fmp_wait_context {
 struct fmp_cpu *ap;
#ifdef SYLE_WINDOWS_GUEST
 uint64_t start;
#endif
};
static bool fmp_hp_wait_idle(void *c){return fmp_idle(((struct fmp_wait_context*)c)->ap);}
static bool fmp_hp_wait_fault(void *c){return fmp_faulted(((struct fmp_wait_context*)c)->ap);}
static bool fmp_hp_wait_ok(void *c){
 struct fmp_wait_context *w=c;
#ifdef SYLE_WINDOWS_GUEST
 uint64_t ticks=fmp_tsc()-w->start;
 win_wait[w->ap->op].calls++;win_wait[w->ap->op].ticks+=ticks;
#endif
 return w->ap->ok;
}
static void fmp_hp_wait_timeout(void *c){
 struct fmp_cpu *ap=((struct fmp_wait_context*)c)->ap;
 log_text("FMG.HOST_AP_TIMEOUT resources_retained cpu=");log_hex(ap->id);log_text("\n");
}
static void fmp_hp_fatal(void *c){(void)c;fatal();}
static bool fmp_wait(struct fmp_cpu *ap){
 struct fmp_wait_context w={.ap=ap};
#ifdef SYLE_WINDOWS_GUEST
 w.start=fmp_tsc();
#endif
 return syle_hp_wait(UINT64_C(100000000),&w,fmp_hp_wait_idle,fmp_hp_wait_fault,
  fmp_hp_wait_ok,fmp_hp_wait_timeout,fmp_hp_fatal,0);
}
static bool fmp_call(unsigned id,enum fmp_operation op,uint64_t a,uint64_t b){
 if(!id||id>=FMP_HOST_CPUS)return false;
 struct fmp_cpu *ap=&host_pool.aps[id-1];
 fmp_submit(ap,op,a,b);
 return fmp_wait(ap);
}
/* Bound cross-core timestamp skew by the shortest measured round trip. */
static uint64_t fmp_hp_clock(void *c){(void)c;return fmp_tsc();}
static bool fmp_hp_remote_clock(void *c,uint64_t *value){
 unsigned id=*(const unsigned*)c;
 if(!fmp_call(id,FMP_TSC,0,0))return false;
 *value=host_pool.aps[id-1].value;
 return true;
}
static void fmp_calibrate_tsc(unsigned id){
 syle_hp_calibrate_tsc(&host_pool.aps[id-1].tsc_uncertainty,&id,fmp_hp_clock,fmp_hp_remote_clock,fmp_hp_fatal);
}
static void fmp_hp_report_row(void *c,unsigned id,struct syle_hp_report_row *r){
 (void)c;struct fmp_cpu *ap=&host_pool.aps[id-1];
 *r=(struct syle_hp_report_row){
  .entries=ap->entries,.l1_pairs=ap->l1_pairs,.nested_pairs=ap->nested_pairs,.overlap_ticks=ap->overlap_ticks,
  .tsc_uncertainty=ap->tsc_uncertainty,.cross_ipis=host_pool.cross_ipis,.shootdowns=ap->shootdowns,
  .host_ipis=ap->host_ipis,.bsp_flushes=host_pool.bsp_flushes,.nested_flushes=ap->nested_flushes,
  .all_l1_overlaps=host_pool.all_l1_overlaps,.all_nested_overlaps=host_pool.all_nested_overlaps,
  .ap_vmx_active=ap->session.host.cpu.active,.ap_vmxon=ap->session.host.cpu.page,.ap_vmcs=ap->session.host.vmcs.page,
 };
 ap->entries=ap->l1_pairs=ap->nested_pairs=ap->overlap_ticks=ap->shootdowns=ap->nested_flushes=0;
}
static void fmp_hp_reset_totals(void *c){
 (void)c;host_pool.cross_ipis=host_pool.bsp_flushes=host_pool.all_l1_overlaps=host_pool.all_nested_overlaps=0;
}
static void fmp_hp_log_text(void *c,const char *s){(void)c;log_text(s);}
static void fmp_hp_log_hex(void *c,uint64_t v){(void)c;log_hex(v);}
static void fmp_report(void){
 const struct syle_hp_report_ops ops={0,fmp_hp_report_row,fmp_hp_reset_totals,fmp_hp_log_text,fmp_hp_log_hex};
 syle_hp_report(FMP_HOST_CPUS?FMP_HOST_CPUS-1:0,&ops);
}

static bool fmp_hp_ap_quiescent(void *c,unsigned i){
 (void)c;struct fmp_cpu *ap=&host_pool.aps[i];
 return fmp_idle(ap)&&host_ap_online(ap->cpu)&&!fmp_faulted(ap);
}
static bool fmp_quiescent(void){
 if(host_pool.selected||!FMP_HOST_CPUS)return false;
 return syle_hp_quiescent(0,host_pool.bsp_id,fmp_lapic_id(),FMP_HOST_CPUS-1,0,fmp_hp_ap_quiescent);
}
#ifdef FMP_EXIT_SNAPSHOT
static uint64_t *fmp_cached_field(uint32_t field){
 struct firmware_ap_cpu *vcpu=&firmware_vm.aps[host_pool.selected-1];
 if(host_pool.aps[fmp_owner(host_pool.selected)-1].session.backend.current!=vcpu->page)return NULL;
 for(unsigned i=0;i<vcpu->exit_cached;i++)
  if(fmp_exit_fields[i]==field)return &vcpu->exit_fields[i];
 return NULL;
}
static bool fmp_read(uint32_t field,uint64_t *value){
 unsigned owner=fmp_owner(host_pool.selected);
 if(!owner)return lvb_read(&host_pool.bsp.backend,field,value);
 const uint64_t *cached=fmp_cached_field(field);
 if(cached){*value=*cached;return true;}
 if(!fmp_call(owner,FMP_READ,field,0))return false;
 *value=host_pool.aps[owner-1].value;
 return true;
}
static bool fmp_write(uint32_t field,uint64_t value){
 unsigned owner=fmp_owner(host_pool.selected);
 if(!owner)return host_pool.bsp.ops.vmwrite(host_pool.bsp.ops.context,field,value);
#ifdef SYLE_RUNTIME_PARALLEL
 if(host_pool.stage_entry){
  struct fmp_cpu *ap=&host_pool.aps[owner-1];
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
static bool fmp_switch(uint64_t from,uint64_t to){
#ifdef SYLE_NESTED_VMX
 if(firmware_vm.nested_enabled&&firmware_vm.nested_current->cpu.page&&
    (from==firmware_vm.nested_current->cpu.page||to==firmware_vm.nested_current->cpu.page)){
  unsigned id=firmware_vm.nested_current-firmware_vm.nested,owner=fmp_owner(id);
  if(host_pool.selected!=id)return false;
  if(id)firmware_vm.aps[id-1].exit_cached=0;
  return owner?fmp_call(owner,FMP_SWITCH,from,to):lvb_switch_current(&host_pool.bsp.backend,from,to);
 }
#endif
 if(host_pool.selected){
  unsigned owner=fmp_owner(host_pool.selected);
  if(from!=firmware_vm.aps[host_pool.selected-1].page||to!=host_pool.bsp.host.vmcs.page)return false;
  if(owner){
   if(host_pool.aps[owner-1].session.backend.current!=from||host_pool.bsp.backend.current!=to)return false;
  }else if(!lvb_switch_current(&host_pool.bsp.backend,from,to))return false;
  host_pool.selected=0;
  return true;
 }
 if(from!=host_pool.bsp.host.vmcs.page||host_pool.bsp.backend.current!=from||!firmware_vm.selected_ap||
    firmware_vm.selected_ap>=FW_CPU_COUNT||to!=firmware_ap.page)return false;
 unsigned owner=fmp_owner(firmware_vm.selected_ap);
 if(owner){
  uint64_t current=host_pool.aps[owner-1].session.backend.current;
  if(current!=to&&!fmp_call(owner,FMP_SWITCH,current,to))return false;
 }else if(!lvb_switch_current(&host_pool.bsp.backend,from,to))return false;
 host_pool.selected=firmware_vm.selected_ap;
 return true;
}
static bool fmp_reset_vcpu(unsigned id){
 unsigned owner=fmp_owner(id);
 firmware_vm.aps[id-1].exit_cached=0;
 return owner?fmp_call(owner,FMP_RESET,0,0):
              fwh_program_reset(&host_pool.bsp.host,(uintptr_t)(fallback_stack+sizeof fallback_stack),(uintptr_t)fallback);
}
static bool fmp_hp_ap_idle(void *c,unsigned i){(void)c;return fmp_idle(&host_pool.aps[i]);}
static bool fmp_hp_ap_active(void *c,unsigned i){(void)c;return host_pool.aps[i].session.host.cpu.active;}
static bool fmp_hp_bsp_invept(void *c,uint64_t root){(void)c;return host_pool.bsp.ops.invept(host_pool.bsp.ops.context,root);}
static void fmp_hp_submit_shootdown(void *c,unsigned i,uint64_t root){(void)c;fmp_submit(&host_pool.aps[i],FMP_SHOOTDOWN,root,0);}
static bool fmp_hp_wait_ap(void *c,unsigned i){(void)c;return fmp_wait(&host_pool.aps[i]);}
static void fmp_hp_shootdown_ack(void *c,unsigned i){(void)c;host_pool.aps[i].shootdowns++;}
static bool fmp_shared_invept(void){
 const struct syle_hp_invept_ops ops={0,fmp_hp_ap_idle,fmp_hp_ap_active,fmp_hp_bsp_invept,
  fmp_hp_submit_shootdown,fmp_hp_wait_ap,fmp_hp_shootdown_ack};
 return FMP_HOST_CPUS&&syle_hp_shared_invept(FMP_HOST_CPUS-1,host_pool.bsp.host.cpu.active,
  firmware_vm.memory.eptp,&ops);
}
static enum lvs_result fmp_run_remote(void){
 unsigned owner=fmp_owner(host_pool.selected);
 if(!owner)return FMP_RUN_STATE(host_pool.selected,&firmware_ap.execution.state,&firmware_ap.execution.state_ops);
 if(!fmp_call(owner,FMP_RUN,0,host_pool.selected))fatal();
 struct fmp_cpu *ap=&host_pool.aps[owner-1];
 if(ap->run==LVS_EXIT)ap->entries++;
 return ap->run;
}

static inline uint64_t fmp_overlap(const struct lvn_context *local,const struct lvn_context *remote,uint64_t uncertainty){
 return syle_hp_overlap_ticks(local->entry_tsc,local->exit_tsc,remote->entry_tsc,remote->exit_tsc,uncertainty);
}
#ifndef SYLE_RUNTIME_PARALLEL
typedef __uint128_t fmp_cpu_mask;
static inline fmp_cpu_mask fmp_cpu_bit(unsigned id){return (fmp_cpu_mask)1<<id;}
static bool fmp_hp_in_mask(void *c,unsigned id){return (*(const fmp_cpu_mask*)c&fmp_cpu_bit(id))!=0;}
static void fmp_hp_ap_span(void *c,unsigned id,uint64_t *entry,uint64_t *exit,uint64_t *skew){
 (void)c;
 const struct lvn_context *remote=&firmware_vm.aps[id-1].execution.native;
 *entry=remote->entry_tsc;*exit=remote->exit_tsc;*skew=host_pool.aps[id-1].tsc_uncertainty;
}
static void fmp_hp_pair(void *c,unsigned id,uint64_t overlap,bool nested){
 (void)c;struct fmp_cpu *ap=&host_pool.aps[id-1];
 if(nested){ap->nested_pairs++;ap->overlap_ticks+=overlap;}
 else ap->l1_pairs++;
}
static void fmp_hp_all(void *c,bool nested){
 (void)c;if(nested)host_pool.all_nested_overlaps++;else host_pool.all_l1_overlaps++;
}
static void fmp_count_overlap(fmp_cpu_mask mask,bool nested){
 const struct syle_hp_overlap_ops ops={&mask,fmp_hp_in_mask,fmp_hp_ap_span,fmp_hp_pair,fmp_hp_all};
 const bool all=mask==(~(fmp_cpu_mask)0>>(128-FW_CPU_COUNT));
 syle_hp_count_overlap(firmware_vm.bsp.native.entry_tsc,firmware_vm.bsp.native.exit_tsc,FW_CPU_COUNT,all,nested,&ops);
}
static void fmp_l1_group_run(fmp_cpu_mask mask,enum lvs_result *bsp_result){
 for(unsigned id=1;id<FW_CPU_COUNT;id++)
  if(mask&(fmp_cpu_bit(id)))fmp_submit(&host_pool.aps[id-1],FMP_RUN,1,id);
 if(bsp_result)*bsp_result=FMP_RUN_STATE(0,&firmware_vm.bsp.state,&firmware_vm.bsp.state_ops);
 fmp_cpu_mask entered=1;
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  if(!(mask&(fmp_cpu_bit(id))))continue;
  struct fmp_cpu *ap=&host_pool.aps[id-1];
  if(!fmp_wait(ap))fatal();
  if(ap->run==LVS_EXIT){
   ap->entries++;
   if(!(ap->run_reason>>16))entered|=fmp_cpu_bit(id);
  }
 }
 if(!safe())fatal();
 uint64_t reason;
 if(bsp_result&&*bsp_result==LVS_EXIT&&lvb_read(&host_pool.bsp.backend,0x4402,&reason)&&!(reason>>16))
  fmp_count_overlap(entered,false);
}

#endif /* fixed one-to-one host profile */

#ifdef SYLE_NESTED_VMX
static bool fmp_vmcs_batch(struct nested_vmcs_batch *batch,bool write){
 return fmp_call(fmp_owner(host_pool.selected),write?FMP_WRITE_BATCH:FMP_READ_BATCH,(uintptr_t)batch,0);
}
static bool fmp_nested_invept(unsigned id,uint64_t eptp){
 id=fmp_owner(id);
 if(id){
  if(!fmp_call(id,FMP_INVEPT,eptp,0))return false;
  host_pool.aps[id-1].nested_flushes++;
 }else{
  if(!host_pool.bsp.ops.invept(host_pool.bsp.ops.context,eptp))return false;
  host_pool.bsp_flushes++;
 }
 return true;
}
#ifndef SYLE_RUNTIME_PARALLEL
static bool fmp_owner_switch(unsigned id,uint64_t from,uint64_t to){
 return id?fmp_call(id,FMP_SWITCH,from,to):lvb_switch_current(&host_pool.bsp.backend,from,to);
}

#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_NESTED_VMX)
static bool nested_win_has_event(unsigned id);
#endif
/* Prepare suspended peers without changing the coordinator's current owner.
 * Each submitted VM-entry finishes before any of these exits is emulated.
 * A prefetched exit is consumed once, in that vCPU's normal dispatch slot. */
static enum lvs_result fmp_nested_run(struct nested_l1_context *local,bool pair){
 const unsigned owner=local-firmware_vm.nested;
 if(!pair||host_pool.count<FW_CPU_COUNT)return owner?fmp_run_remote():FMP_RUN_STATE(0,&firmware_vm.bsp.state,&firmware_vm.bsp.state_ops);
 bool run[NESTED_L1_CPUS]={0};
 fmp_cpu_mask entered=0;
 uint32_t resume[NESTED_L1_CPUS];
 enum lvs_result outcomes[NESTED_L1_CPUS];
 run[owner]=true;
 for(unsigned id=0;id<FW_CPU_COUNT;id++){
  struct nested_l1_context *peer=&firmware_vm.nested[id];
  if(id==owner||!peer->entry.suspended||peer->entry.halted||peer->entry.prefetched)continue;
#ifdef SYLE_WINDOWS_GUEST
  if(nested_win_has_event(id))continue;
#endif
#ifdef SYLE_L2_TSC_SCALING
  if(peer->entry.tsc_sequence&&!m2_hv_ref_sequence_valid(peer->entry.tsc_sequence))continue;
#endif
  uint64_t ticks;
  if(!nested_preempt_ticks(peer,&ticks))fatal();
  if(!fmp_owner_switch(id,*peer->l1_page,peer->cpu.page))fatal();
  if(!(id?fmp_call(id,FMP_WRITE,0x482e,ticks):host_pool.bsp.ops.vmwrite(host_pool.bsp.ops.context,0x482e,ticks)))fatal();
  resume[id]=peer->l1_native->resume;
  peer->l1_native->resume=peer->cpu.launched;
  run[id]=true;
 }
 for(unsigned id=1;id<FW_CPU_COUNT;id++)
  if(run[id])fmp_submit(&host_pool.aps[id-1],FMP_RUN,1,id);
 if(run[0])outcomes[0]=FMP_RUN_STATE(0,&firmware_vm.bsp.state,&firmware_vm.bsp.state_ops);
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  if(!run[id])continue;
  struct fmp_cpu *ap=&host_pool.aps[id-1];
  if(!fmp_wait(ap))fatal();
  outcomes[id]=ap->run;
  if(ap->run==LVS_EXIT)ap->entries++;
  if(ap->run==LVS_EXIT&&!(ap->run_reason>>16))entered|=fmp_cpu_bit(id);
 }
 if(!safe())fatal();
 uint64_t reason;
 if(run[0]&&outcomes[0]==LVS_EXIT&&lvb_read(&host_pool.bsp.backend,0x4402,&reason)&&!(reason>>16))
  fmp_count_overlap(entered|1u,true);
 for(unsigned id=0;id<FW_CPU_COUNT;id++){
  if(!run[id]||id==owner)continue;
  struct nested_l1_context *peer=&firmware_vm.nested[id];
  peer->l1_native->resume=resume[id];
  peer->entry.outcome=outcomes[id];
  peer->entry.prefetched=true;
  if(!fmp_owner_switch(id,peer->cpu.page,*peer->l1_page))fatal();
 }
 return outcomes[owner];
}
#else
#include "../../hvpp/hv/vmx/nested/vmx_nested_parallel.h"
static unsigned fmp_np_owner(void *c,unsigned id){(void)c;return fmp_owner(id);}
static bool fmp_np_eligible(void *c,unsigned id){
 (void)c;
 struct nested_l1_context *peer=&firmware_vm.nested[id];
 if(!peer->entry.suspended||peer->entry.halted||peer->entry.prefetched||(id&&peer->pause_backoff))return false;
#ifdef SYLE_L2_TSC_SCALING
 if(peer->entry.tsc_sequence&&!m2_hv_ref_sequence_valid(peer->entry.tsc_sequence))return false;
#endif
 return true;
}
static bool fmp_np_prepare(void *c,unsigned owner,unsigned id,uint64_t *prev_page,unsigned *prev_resume){
 (void)c;
 struct nested_l1_context *peer=&firmware_vm.nested[id];
 uint64_t ticks=0;
 if(!nested_preempt_ticks(peer,&ticks))fatal();
 uint64_t current=owner?host_pool.aps[owner-1].session.backend.current:host_pool.bsp.backend.current;
 if(owner){
  if(!fmp_call(owner,FMP_SWITCH,current,peer->cpu.page)||!fmp_call(owner,FMP_WRITE,0x482e,ticks))fatal();
 }else if(!lvb_switch_current(&host_pool.bsp.backend,current,peer->cpu.page)||
          !host_pool.bsp.ops.vmwrite(host_pool.bsp.ops.context,0x482e,ticks))fatal();
 *prev_page=current;*prev_resume=peer->l1_native->resume;
 peer->l1_native->resume=peer->cpu.launched;
 return true;
}
static void fmp_np_submit(void *c,unsigned owner,unsigned id){
 (void)c;fmp_submit(&host_pool.aps[owner-1],FMP_RUN,1,id);
}
static enum lvs_result fmp_np_run_bsp(void *c,unsigned id,bool *valid_exit){
 (void)c;
 struct nested_l1_context *p=&firmware_vm.nested[id];
 enum lvs_result r=firmware_run_cpu(id,0,p->l1_state,p->l1_ops,0,0);
 *valid_exit=false;
 if(r==LVS_EXIT&&p->l1_native->entry_status==1){
  uint64_t reason=0;
  if(!lvb_read(&host_pool.bsp.backend,0x4402,&reason))fatal();
  *valid_exit=!(reason>>16);
 }
 return r;
}
static enum lvs_result fmp_np_wait_ap(void *c,unsigned owner,bool *valid_exit){
 (void)c;
 struct fmp_cpu *ap=&host_pool.aps[owner-1];
 if(!fmp_wait(ap))fatal();
 *valid_exit=false;
 if(ap->run==LVS_EXIT){ap->entries++;*valid_exit=!(ap->run_reason>>16);}
 return ap->run;
}
static void fmp_np_account(void *c,unsigned owner,unsigned id,bool valid_exit,
                           uint64_t *entry_tsc,uint64_t *exit_tsc,uint64_t *skew){
 (void)c;(void)valid_exit;
 struct nested_l1_context *p=&firmware_vm.nested[id];
 *entry_tsc=p->l1_native->entry_tsc;*exit_tsc=p->l1_native->exit_tsc;
 *skew=owner?host_pool.aps[owner-1].tsc_uncertainty:0;
}
static void fmp_np_pair_overlap(void *c,unsigned oa,unsigned va,unsigned ob,unsigned vb,uint64_t total_skew){
 (void)c;
 uint64_t overlap=fmp_overlap(firmware_vm.nested[va].l1_native,firmware_vm.nested[vb].l1_native,total_skew);
 if(!overlap)return;
 host_pool.aps[ob-1].nested_pairs++;host_pool.aps[ob-1].overlap_ticks+=overlap;
 if(oa){host_pool.aps[oa-1].nested_pairs++;host_pool.aps[oa-1].overlap_ticks+=overlap;}
}
static void fmp_np_all_overlap(void *c){(void)c;host_pool.all_nested_overlaps++;}
static void fmp_np_restore(void *c,unsigned owner,unsigned id,uint64_t prev_page,unsigned prev_resume,
                           enum lvs_result outcome){
 (void)c;
 struct nested_l1_context *peer=&firmware_vm.nested[id];
 peer->l1_native->resume=prev_resume;peer->entry.outcome=outcome;peer->entry.prefetched=true;
 if(owner){
  if(!fmp_call(owner,FMP_SWITCH,peer->cpu.page,prev_page))fatal();
 }else if(!lvb_switch_current(&host_pool.bsp.backend,peer->cpu.page,prev_page))fatal();
}
static enum lvs_result fmp_nested_run(struct nested_l1_context *local,bool pair){
 unsigned local_id=(unsigned)(local-firmware_vm.nested);
 const struct vmx_nested_parallel_io io={
  .ctx=&firmware_vm,.vcpu_count=FW_CPU_COUNT,.host_cpu_count=FMP_HOST_CPUS,
  .local_vcpu_id=local_id,.local_owner=fmp_owner(local_id),.pair=pair,
  .owner_of=fmp_np_owner,.peer_eligible=fmp_np_eligible,.prepare_peer=fmp_np_prepare,
  .submit_ap=fmp_np_submit,.run_bsp=fmp_np_run_bsp,.wait_ap=fmp_np_wait_ap,
  .account_overlap=fmp_np_account,.record_pair_overlap=fmp_np_pair_overlap,
  .record_all_overlap=fmp_np_all_overlap,.restore_peer=fmp_np_restore,
 };
 return vmx_nested_run_parallel_group(&io);
}
#endif
#endif
#define log_text observation_text
#define log_hex observation_hex
#endif
static bool firmware_cmos_port(uint64_t g[15],unsigned port,uint64_t rip,uint64_t q,unsigned len,
 uint64_t cs,uint64_t flags,uint64_t blocking,uint64_t pending_debug,uint64_t vector,bool bsp);
#include "../../hvpp/vm/devices/pio_adapters.h"
#include "../arch/x86/vmx/io_instruction.h"
#include "../../hvpp/boot/ap_runtime.h"
static bool firmware_apic_mov(const struct fmm_memory *m,const struct fat_exit *e,
                              const uint64_t *g,struct guest_mmio_mov *mov){
 return firmware_device_mov(m,e,g,mov,0xfee00000,4);
}
static size_t ap_rt_io_fetch(void *ctx,uint64_t rip,uint8_t bytes[15]){
 (void)ctx;return io_instruction_fetch(rip,bytes);
}
static bool ap_rt_vmwrite(void *ctx,uint32_t field,uint64_t value){
 (void)ctx;return wr(field,value);
}
static bool ap_rt_vmread(void *ctx,uint32_t field,uint64_t *value){
 (void)ctx;return rd(field,value);
}
static bool linux_imcr_io(uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 return syle_ap_imcr_io(g,rip,q,len,&firmware_vm.smp.imcr_index,&firmware_vm.smp.imcr,0,ap_rt_io_fetch,ap_rt_vmwrite);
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
 const bool advertise_topology=true;
#else
 const bool advertise_topology=false;
#endif
 syle_ap_cpu_identity(leaf,sub,id,FW_CPU_COUNT,advertise_topology,r);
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
 case VM_PIO_CONSOLE_CONFIG:return console_cpu_config(g,ip,q,len);
 case VM_PIO_DISK_CONFIG:
  if(firmware_vm.devices.state->disk_attached)return disk_cpu_io(&firmware_vm,g,ip,q,len,true);
  __attribute__((fallthrough));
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
 return syle_ap_clock_read_exit(reason,0,ap_rt_vmread);
}
#ifdef SYLE_NESTED_VMX
static bool linux_nested_register_exit(uint64_t reason){
 return syle_ap_nested_register_exit(reason,0,ap_rt_vmread);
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
#ifdef SYLE_HOST_PARALLEL
#undef log_text
#undef log_hex
#include "../../hvpp/boot/runtime_parallel.h"
_Static_assert(1+HOST_AP_LIMIT<=SYLE_RP_MAX_OWNERS,"runtime parallel owner capacity");

static struct syle_rp_lane_info rp_lane_info(const struct lvh_context *lane){
 return (struct syle_rp_lane_info){lane->cpu.page,lane->vmcs.page,lane->host.tr_base,lane->host.idt_base};
}
static bool rp_open_lane(void *ctx,unsigned owner,uint64_t *stage,struct syle_rp_lane_info *info){
 (void)ctx;
 struct fmp_cpu *ap=&host_pool.aps[owner-1];
 if(!fmp_call(owner,FMP_OPEN,0,0)){
  *stage=ap->session.host.open_stage;
  return false;
 }
 *info=rp_lane_info(&ap->session.host);
 return true;
}
static void rp_calibrate(void *ctx,unsigned owner){(void)ctx;fmp_calibrate_tsc(owner);}
static void rp_log_text(void *ctx,const char *s){(void)ctx;log_text(s);}
static void rp_log_hex(void *ctx,uint64_t v){(void)ctx;log_hex(v);}
static void rp_fatal(void *ctx){(void)ctx;fatal();}
static bool fmp_open_lanes(void){
 const struct syle_rp_lane_ops ops={
  .host_cpus=FMP_HOST_CPUS,.guest_vcpus=FW_CPU_COUNT,.bsp_info=rp_lane_info(&host_pool.bsp.host),
  .open_lane=rp_open_lane,.calibrate_tsc=rp_calibrate,.log_text=rp_log_text,.log_hex=rp_log_hex,.fatal=rp_fatal,
 };
 return syle_rp_open_lanes(&ops);
}
static bool rp_release_vcpu(void *ctx,unsigned id,bool *released,unsigned *owner,uint64_t *entries){
 (void)ctx;
 struct firmware_ap_cpu *vcpu=&firmware_vm.aps[id-1];
 if(!vcpu->page)return true;
 *owner=fmp_owner(id);
 if(!(*owner?fmp_call(*owner,FMP_CLEAR,vcpu->page,0):host_pool.bsp.ops.vmclear(host_pool.bsp.ops.context,vcpu->page)))return false;
 if(!release(0,vcpu->page))return false;
 vcpu->page=0;
 *released=true;
 *entries=vcpu->entries;
 return true;
}
static bool fmp_release_vcpus(void){
 const struct syle_rp_release_ops ops={
  .guest_vcpus=FW_CPU_COUNT,.release_vcpu=rp_release_vcpu,.log_text=rp_log_text,.log_hex=rp_log_hex,
 };
 return syle_rp_release_vcpus(&ops);
}

#ifdef SYLE_RUNTIME_PARALLEL
static bool rp_clock_sync(void *ctx){(void)ctx;return clock_sync();}
static uint64_t rp_reference_now(void *ctx){(void)ctx;return firmware_vm.bsp.firmware_apic.reference;}
static bool rp_check_candidate(void *ctx,unsigned id,bool *runnable){
 (void)ctx;
 *runnable=false;
 struct firmware_ap_cpu *ap=&firmware_vm.aps[id-1];
#ifdef SYLE_NESTED_VMX
 if(firmware_vm.nested_enabled&&firmware_vm.nested[id].pause_backoff){
  firmware_vm.nested[id].pause_backoff--;
  return true;
 }
#endif
 if(ap->pause_until>firmware_vm.bsp.firmware_apic.reference)return true;
 if(!ap->initialized&&!ap->runnable&&ap->halt_if){
  uint64_t now;uint8_t vector;
  if(!linux_lapic_poll(id,&now))return false;
  ap->runnable=guest_apic_select(&ap->execution.lapic,&vector);
 }
 *runnable=ap->runnable;
 return true;
}
#ifdef SYLE_NESTED_VMX
static bool rp_step_nested(void *ctx,unsigned id,bool *keep){
 (void)ctx;
 if(firmware_vm.nested_enabled&&firmware_vm.nested[id].entry.suspended){
  firmware_vm.selected_ap=id;
  if(!firmware_ap_step())return false;
  *keep=!firmware_vm.nested[id].entry.suspended&&firmware_ap.runnable;
  firmware_vm.selected_ap=1;
 }
 return true;
}
#endif
#ifdef SYLE_TRACE_L1_LATENCY
static void rp_latency_slot(void *ctx,unsigned id,bool entering,bool runnable,uint64_t now){
 (void)ctx;l1_latency_slot(id,entering,runnable,now);
}
static bool rp_sample_tsc(void *ctx,uint64_t *tsc){
 (void)ctx;
 struct lhc_sample sample;
 if(!clock_source.sample(clock_source.ctx,&sample))return false;
 *tsc=sample.tsc;
 return true;
}
static bool rp_is_runnable(void *ctx,unsigned id){(void)ctx;return firmware_vm.aps[id-1].runnable;}
#endif
static bool rp_prepare_ap(void *ctx,unsigned owner,unsigned id,unsigned *vector){
 (void)ctx;
 firmware_vm.selected_ap=id;
 if(!firmware_ap_sample()||!FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page))return false;
 if(owner&&host_pool.aps[owner-1].entry_write_count)fatal();
 host_pool.stage_entry=owner!=0;
 bool ok=firmware_ap_prepare_entry(vector)&&firmware_ap_tsc_update();
 host_pool.stage_entry=false;
 if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
 if(!ok)return false;
 if(firmware_ap.tsc_sequence)firmware_vm.smp.scaled_ap_slots++;
 return true;
}
static void rp_submit_remote(void *ctx,unsigned owner,unsigned id,unsigned vector){
 (void)ctx;fmp_submit(&host_pool.aps[owner-1],FMP_RUN,vector?1:2,id);
}
static enum lvs_result rp_run_bsp(void *ctx){
 (void)ctx;return firmware_run_cpu(0,0,&firmware_vm.bsp.state,&firmware_vm.bsp.state_ops,0,0);
}
static bool rp_run_local_ap(void *ctx,unsigned id,enum lvs_result *outcome){
 (void)ctx;
 firmware_vm.selected_ap=id;
 if(!FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page))fatal();
 *outcome=firmware_run_cpu(id,0,&firmware_ap.execution.state,&firmware_ap.execution.state_ops,0,0);
 if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
 return true;
}
static enum lvs_result rp_wait_remote(void *ctx,unsigned owner){
 (void)ctx;
 struct fmp_cpu *ap=&host_pool.aps[owner-1];
 if(!fmp_wait(ap))fatal();
 if(ap->run==LVS_EXIT)ap->entries++;
 return ap->run;
}
static bool rp_host_safe(void *ctx){(void)ctx;return safe();}
static bool rp_collect_ap_exit(void *ctx,unsigned id,enum lvs_result outcome,unsigned vector){
 (void)ctx;
 firmware_vm.selected_ap=id;
 if(!FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page))return false;
 bool ok=firmware_ap_collect_exit(outcome,vector);
 if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
 return ok;
}
static void rp_get_tsc_span(void *ctx,unsigned owner,unsigned id,bool bsp,struct syle_rp_tsc_span *span){
 (void)ctx;
 const struct lvn_context *entry=bsp?&firmware_vm.bsp.native:&firmware_vm.aps[id-1].execution.native;
 if(entry->entry_status!=1)return;
 *span=(struct syle_rp_tsc_span){true,entry->entry_tsc,entry->exit_tsc,
                                owner?host_pool.aps[owner-1].tsc_uncertainty:0};
}
static void rp_record_pair(void *ctx,unsigned owner){(void)ctx;host_pool.aps[owner-1].l1_pairs++;}
static void rp_record_all(void *ctx){(void)ctx;host_pool.all_l1_overlaps++;}
static bool rp_dispatch_burst(void *ctx,unsigned id){
 (void)ctx;
 firmware_vm.selected_ap=id;
 if(!FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_ap.page))return false;
  bool ok=firmware_ap_dispatch_entry();
#ifdef SYLE_NESTED_VMX
  /* A register-only KVM VMCS access with IF clear can continue on its
   * owner without waiting for the next rotation through the other vCPUs. */
  for(unsigned i=1;i<16&&ok&&firmware_vm.nested_enabled&&firmware_ap.runnable&&
      linux_nested_register_exit(firmware_ap.last_reason);i++)
   ok=firmware_ap_collect_exit(FW_AP_RUN(),0)&&firmware_ap_dispatch_entry();
#endif
  /* The watchdog reads HPET around a TSC sample with interrupts off.
   * Keep the read sequence on this AP before rotating the group. */
  for(unsigned i=0;i<3&&ok&&firmware_ap.runnable&&linux_clock_read_exit(firmware_ap.last_reason);i++)
   ok=firmware_ap_tsc_update()&&firmware_ap_collect_exit(FW_AP_RUN(),0)&&firmware_ap_dispatch_entry();
  /* Linux sends a physical IPI through multiple xAPIC accesses with
   * interrupts disabled. Finish a bounded sequence on the sender before
   * rotating it out, committing every destination before the next entry. */
  for(unsigned i=0;i<16&&ok&&FW_CPU_COUNT>32&&firmware_ap.runnable&&
      firmware_ap.last_reason==48&&(firmware_ap.last_operand==0xfee00300||
                                     firmware_ap.last_operand==0xfee00310);i++){
   uint64_t flags;
   if(!rd(0x6820,&flags)){ok=false;break;}
   if(flags&512)break;
   unsigned vector=0;
   ok=firmware_ap_prepare_entry(&vector)&&firmware_ap_tsc_update();
   if(ok)ok=firmware_ap_collect_exit(FW_AP_RUN(),vector)&&firmware_ap_dispatch_entry();
  }
  if(!FW_SWITCH(firmware_ap.page,host_pool.bsp.host.vmcs.page))fatal();
 return ok;
}
static void rp_reset_selected_ap(void *ctx){(void)ctx;firmware_vm.selected_ap=1;}
static bool rp_should_drop(void *ctx,unsigned id){
 (void)ctx;
 const struct firmware_ap_cpu *ap=&firmware_vm.aps[id-1];
 return
#ifdef SYLE_NESTED_VMX
  (firmware_vm.nested_enabled&&firmware_vm.nested[id].entry.suspended)||
#endif
  !ap->runnable||ap->last_reason==40||ap->last_reason==52;
}
static bool fmp_runtime_group(enum lvs_result *outcome){
 const struct syle_rp_group_ops ops={
  .host_cpus=FMP_HOST_CPUS,.guest_vcpus=FW_CPU_COUNT,.host_cursors=firmware_vm.smp.host_cursor,
  .clock_sync=rp_clock_sync,.reference_now=rp_reference_now,.check_candidate=rp_check_candidate,
#ifdef SYLE_NESTED_VMX
  .step_nested_suspended=rp_step_nested,
#endif
#ifdef SYLE_TRACE_L1_LATENCY
  .latency_slot=rp_latency_slot,.sample_tsc=rp_sample_tsc,.is_runnable=rp_is_runnable,
#endif
  .prepare_ap=rp_prepare_ap,.submit_remote=rp_submit_remote,.run_bsp=rp_run_bsp,
  .run_local_ap=rp_run_local_ap,.wait_remote=rp_wait_remote,.host_safe=rp_host_safe,.fatal=rp_fatal,
  .collect_ap_exit=rp_collect_ap_exit,.get_tsc_span=rp_get_tsc_span,.record_pair_overlap=rp_record_pair,
  .record_all_overlap=rp_record_all,.dispatch_ap_burst=rp_dispatch_burst,.reset_selected_ap=rp_reset_selected_ap,
  .should_drop_ap=rp_should_drop,
 };
 return syle_rp_runtime_group(&ops,outcome);
}
#endif
#define log_text observation_text
#define log_hex observation_hex
#endif
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
static void pci_pt_deliver_pending(void){
#ifdef SYLE_WINDOWS_GUEST
 uint8_t vec=0,dest=0;
 if(!firmware_vm.interrupts.active)return;
 while(pci_pt_take_irq(&vec,&dest)){
  if(dest==0||dest>=FW_CPU_COUNT){
   if(guest_apic_enqueue(&firmware_vm.bsp.lapic,vec,false))perf_queue("msi",vec,dest);
  }
#ifdef SYLE_GUEST_SMP
  else{
   (void)guest_apic_enqueue(&firmware_vm.aps[dest-1].execution.lapic,vec,false);
   firmware_vm.aps[dest-1].runnable=true;
  }
#endif
 }
#endif
}
#endif
static bool firmware_cmos_port(uint64_t g[15],unsigned port,uint64_t rip,uint64_t q,unsigned len,
 uint64_t cs,uint64_t flags,uint64_t blocking,uint64_t pending_debug,uint64_t vector,bool bsp){
 (void)port;
#ifdef SYLE_GUEST_SMP
   if(port==0x71&&firmware_vm.devices.state->rtc.rtc.index==15&&firmware_vm.smp.handoff){
    uint8_t op[15];size_t count=io_instruction_fetch(rip,op);
    if((q&7)||!vmx_scalar_io_encoding(q,len,op,count)||(!(q&64)&&(uint16_t)g[3]!=port))return false;
    if(!wr(0x681e,rip+len))return false;
    if(q&8)g[0]=(g[0]&~UINT64_C(255))|firmware_vm.smp.shutdown_code;
    else firmware_vm.smp.shutdown_code=(uint8_t)g[0];
    return true;
   }
#endif
   if(bsp&&!clock_sync())return false;
   if(q==UINT64_C(0x700008)){
    struct fat_exit e={.rip=rip,.qualification=q,.reason=30,.rflags=flags,
     .blocking=blocking,.pending_debug=pending_debug,.vectoring=(uint32_t)vector};
    uint64_t dr7,event;uint8_t bytes[15];size_t available=io_instruction_fetch(rip,bytes);
    log_text("OVMF.CMOS_INDEX actual_bytes available=");log_hex(available);
    for(size_t i=0;i<available;i++){log_text(" byte=");log_hex(bytes[i]);}
    log_text(" len=");log_hex(len);log_text(" actual_dx=");log_hex(g[3]&0xffff);
    log_text(" index=");log_hex(firmware_vm.devices.state->rtc.rtc.index);log_text(" private_nmi_mask=");log_hex(firmware_vm.devices.state->rtc.rtc.nmi_mask);
    log_text(" flags=");log_hex(flags);log_text(" blocking=");log_hex(blocking);
    log_text(" pending_debug=");log_hex(pending_debug);log_text(" before_rax=");log_hex(g[0]);log_text("\n");
    if(!firmware_vm.bsp.irq_session.ready||(bsp&&!irq_identity())||!observation_ok()||
       !rd(0x681a,&dr7)||!rd(0x4016,&event))return false;
    e.dr7=dr7;e.entry_event=(uint32_t)event;
    enum fat_result result=fcr_access(FCR_READ_INDEX,&firmware_vm.devices.state->rtc_access,&firmware_vm.devices.state->rtc,g,&e,(unsigned)len,
      (unsigned)(cs&3),bytes,available,true,0,pic_write);
    log_text("OVMF.CMOS_INDEX result=");log_hex((uint64_t)(int64_t)result);
    log_text(" after_rax=");log_hex(g[0]);log_text(" index=");log_hex(firmware_vm.devices.state->rtc.rtc.index);
    log_text(" private_nmi_mask=");log_hex(firmware_vm.devices.state->rtc.rtc.nmi_mask);
    log_text(" owner_pending=");log_hex(firmware_vm.bsp.irq_session.owner.pending);
    log_text(" owner_ISR=");log_hex(firmware_vm.bsp.irq_session.owner.in_service);log_text("\n");
    if(result==FAT_FATAL){firmware_vm.bsp.irq_session.failed=true;fti_quarantine(&firmware_vm.bsp.irq_session.owner);}
    return result==FAT_COMMITTED;
   }
   if(q==UINT64_C(0x710008)&&(firmware_vm.devices.state->rtc.rtc.index==1||firmware_vm.devices.state->rtc.rtc.index==3||firmware_vm.devices.state->rtc.rtc.index==5)){
    struct fat_exit e={.rip=rip,.qualification=q,.reason=30,.rflags=flags,
     .blocking=blocking,.pending_debug=pending_debug,.vectoring=(uint32_t)vector};
    uint64_t dr7,event;uint8_t bytes[15];size_t available=io_instruction_fetch(rip,bytes);
    log_text("OVMF.CMOS_ALARM_READ actual_bytes available=");log_hex(available);
    for(size_t i=0;i<available;i++){log_text(" byte=");log_hex(bytes[i]);}
    log_text(" len=");log_hex(len);log_text(" actual_dx=");log_hex(g[3]&0xffff);
    log_text(" index=");log_hex(firmware_vm.devices.state->rtc.rtc.index);log_text(" private_nmi_mask=");log_hex(firmware_vm.devices.state->rtc.rtc.nmi_mask);
    log_text(" flags=");log_hex(flags);log_text(" blocking=");log_hex(blocking);
    log_text(" pending_debug=");log_hex(pending_debug);log_text(" before_rax=");log_hex(g[0]);log_text("\n");
    if(!firmware_vm.bsp.irq_session.ready||(bsp&&!irq_identity())||!observation_ok()||
       !rd(0x681a,&dr7)||!rd(0x4016,&event))return false;
    e.dr7=dr7;e.entry_event=(uint32_t)event;
    enum fat_result result=fcr_access(FCR_READ_ALARM,&firmware_vm.devices.state->rtc_access,&firmware_vm.devices.state->rtc,g,&e,(unsigned)len,
      (unsigned)(cs&3),bytes,available,true,0,pic_write);
    log_text("OVMF.CMOS_ALARM_READ result=");log_hex((uint64_t)(int64_t)result);
    log_text(" after_rax=");log_hex(g[0]);log_text(" index=");log_hex(firmware_vm.devices.state->rtc.rtc.index);
    log_text(" private_nmi_mask=");log_hex(firmware_vm.devices.state->rtc.rtc.nmi_mask);
    log_text(" owner_pending=");log_hex(firmware_vm.bsp.irq_session.owner.pending);
    log_text(" owner_ISR=");log_hex(firmware_vm.bsp.irq_session.owner.in_service);log_text("\n");
    if(result==FAT_FATAL){firmware_vm.bsp.irq_session.failed=true;fti_quarantine(&firmware_vm.bsp.irq_session.owner);}
    return result==FAT_COMMITTED;
   }
#ifdef SYLE_WINDOWS_GUEST
   if(firmware_vm.interrupts.active&&q==UINT64_C(0x710000)&&
      (lrtc_calendar_register(firmware_vm.devices.state->rtc.rtc.index)||firmware_vm.devices.state->rtc.rtc.index==11)){
    uint8_t bytes[15];size_t count=io_instruction_fetch(rip,bytes);
    if(!vmx_scalar_io_encoding(q,len,bytes,count))return false;
    return fcr_io(&firmware_vm.devices.state->rtc,g,rip,(unsigned)(cs&3),30,q,(unsigned)len,
                  firmware_vm.bsp.firmware_apic.epoch,firmware_vm.bsp.firmware_apic.reference,0,pic_write);
   }
#endif
   if(q==UINT64_C(0x710000)&&firmware_vm.devices.state->rtc.rtc.index!=15){
    struct fat_exit e={.rip=rip,.qualification=q,.reason=30,.rflags=flags,
     .blocking=blocking,.pending_debug=pending_debug,.vectoring=(uint32_t)vector};
    uint64_t dr7,event;uint8_t bytes[15];size_t available=io_instruction_fetch(rip,bytes);
    log_text("OVMF.CMOS_FIXED_WRITE actual_bytes available=");log_hex(available);
    for(size_t i=0;i<available;i++){log_text(" byte=");log_hex(bytes[i]);}
    log_text(" len=");log_hex(len);log_text(" actual_dx=");log_hex(g[3]&0xffff);
    log_text(" index=");log_hex(firmware_vm.devices.state->rtc.rtc.index);log_text(" private_nmi_mask=");log_hex(firmware_vm.devices.state->rtc.rtc.nmi_mask);
    log_text(" flags=");log_hex(flags);log_text(" blocking=");log_hex(blocking);
    log_text(" pending_debug=");log_hex(pending_debug);log_text(" before_rax=");log_hex(g[0]);log_text("\n");
    if(!firmware_vm.bsp.irq_session.ready||(bsp&&!irq_identity())||!observation_ok()||
       !rd(0x681a,&dr7)||!rd(0x4016,&event))return false;
    e.dr7=dr7;e.entry_event=(uint32_t)event;
    enum fat_result result=firmware_vm.devices.state->rtc.rtc.index==13?
      fcr_access(FCR_WRITE_VALID,&firmware_vm.devices.state->rtc_access,&firmware_vm.devices.state->rtc,g,&e,(unsigned)len,(unsigned)(cs&3),bytes,available,true,0,pic_write):
      fcr_access(FCR_WRITE_RATE,&firmware_vm.devices.state->rtc_access,&firmware_vm.devices.state->rtc,g,&e,(unsigned)len,(unsigned)(cs&3),bytes,available,true,0,pic_write);
    log_text("OVMF.CMOS_FIXED_WRITE result=");log_hex((uint64_t)(int64_t)result);
    log_text(" after_rax=");log_hex(g[0]);log_text(" index=");log_hex(firmware_vm.devices.state->rtc.rtc.index);
    log_text(" private_nmi_mask=");log_hex(firmware_vm.devices.state->rtc.rtc.nmi_mask);
    log_text(" owner_pending=");log_hex(firmware_vm.bsp.irq_session.owner.pending);
    log_text(" owner_ISR=");log_hex(firmware_vm.bsp.irq_session.owner.in_service);log_text("\n");
    if(result==FAT_FATAL){firmware_vm.bsp.irq_session.failed=true;fti_quarantine(&firmware_vm.bsp.irq_session.owner);}
    return result==FAT_COMMITTED;
   }
   return fcr_io(&firmware_vm.devices.state->rtc,g,rip,(unsigned)(cs&3),30,q,(unsigned)len,firmware_vm.bsp.firmware_apic.epoch,firmware_vm.bsp.firmware_apic.reference,0,pic_write);
}
#if defined(SYLE_FIRMWARE_CONSOLE) && defined(SYLE_FIRMWARE_DISK)
/* These adapters own pre-effect event/debug admission and RF/shadow/RIP
 * retirement. Other ports retain the legacy dispatcher gate. The caller has
 * already checked exit vectoring and CPL; each adapter checks the instruction. */
static bool dispatch_retiring_io(uint64_t rip,uint64_t q,uint64_t len,bool *handled){
 *handled=true;
 if(!len||len>15||rip>UINT64_MAX-len)return false;
 unsigned port=(unsigned)((q>>16)&0xffff);
 if(port==0xcfb)return persistent_config_probe(rip,q,(unsigned)len);
 if(port==0xcf9)return persistent_reset(rip,q,(unsigned)len);
 if(port==0x64){
#ifdef SYLE_WINDOWS_GUEST
  /* Ordinary keyboard status/commands still belong to the PS/2 controller. */
  if(!(q&8)&&(uint8_t)firmware_vm.bsp.native.gpr[0]==0xfe)
#endif
   return persistent_reset(rip,q,(unsigned)len);
 }
 if(disk_port(&firmware_vm,(uint16_t)port))return disk_dispatch(rip,q,(unsigned)len,false);
 if(firmware_vm.devices.state->disk_attached && port>=0xcfc&&port<=0xcff&&
    (firmware_vm.devices.state->pci.pci.address&0x80ffff00)==0x80001800)
  return disk_dispatch(rip,q,(unsigned)len,true);
 *handled=false;return false;
}
#endif
struct firmware_exit_frame {
 uint64_t rip,len,q,vector,cs,flags,blocking,pending_debug,user_ar,reason;
};
/* Platform admission shared by registered handlers and the remaining fallback. */
static bool firmware_exit_admit(uint64_t reason,struct firmware_exit_frame *out,bool *handled){
 *handled=false;
 uint64_t rip,len,q,vector,cs;
#ifdef SYLE_WINDOWS_GUEST
 uint64_t user_ar=0;
#endif
 if(!traced_rd(0x681e,&rip)||!traced_rd(0x440c,&len)||!traced_rd(0x6400,&q)||!traced_rd(0x4408,&vector))return false;
 if(firmware_vm.bsp.irq_session.ready&&!(vector&0x80000000)){
  if(vector){log_text("OVMF.IRQ vectoring_invalid_payload=");log_hex(vector);log_text(" ignored_per_valid_bit\n");}
  vector=0; /* Logical helper input only; hardware field and raw receipt unchanged. */
 }
 if(vector){log_text("OVMF.CLOCK_APIC reject=vectoring value=");log_hex(vector);log_text("\n");return false;}
 #ifdef SYLE_DEBUG_L1_PF
 if(reason==0 && firmware_vm.bsp.debug_pf.armed){*handled=true;return debug_pf_exit(0,&firmware_vm.bsp,q);}
#endif
 if(!traced_rd(0x0802,&cs))return false;
 if(cs&3){
#ifdef SYLE_FIRMWARE_DISK
  bool allowed=reason==10||reason==16||reason==52;
#ifdef SYLE_WINDOWS_GUEST
  if(reason==15||(reason==40&&win_irq_active()))allowed=true;
#endif
  uint64_t ar;if(!allowed||!rd(0x4816,&ar)||!disk_cs_identity(cs,ar))return false;
#ifdef SYLE_WINDOWS_GUEST
  user_ar=ar;
  if(x86_flat_user32_cs(cs,ar)&&(rip>UINT32_MAX||
     (reason!=52&&len>UINT64_C(0x100000000)-rip)))return false;
#endif
#else
  log_text("OVMF.CLOCK_APIC reject=cpl cs=");log_hex(cs);log_text("\n");return false;
#endif
 }
 uint64_t flags,blocking,pending_debug;
 if(!traced_rd(0x6820,&flags)||!traced_rd(0x4824,&blocking)||!traced_rd(0x6822,&pending_debug))return false;
 if(reason==48||reason==52){log_text("OVMF.CLOCK_APIC instruction_gate reason=");log_hex(reason);log_text(" flags=");log_hex(flags);log_text(" blocking=");log_hex(blocking);log_text(" pending_debug=");log_hex(pending_debug);log_text(" cs=");log_hex(cs);log_text("\n");}
#ifdef SYLE_WINDOWS_GUEST
 /* A running NMI handler can retire instructions normally. Leave the
  * VMCS bit set for hardware IRET and the separate event-injection gate.
  * On bare metal, asynchronous VMX-preemption timer (reason 52) can also
  * fire inside an STI (1) or MOV SS (2) shadow; resuming unchanged preserves
  * architectural shadow semantics. */
 if(blocking==8)blocking=0;
 if(reason==52&&!(blocking&~UINT64_C(0xb)))blocking=0;
#endif
 *out=(struct firmware_exit_frame){.reason=reason,.rip=rip,.len=len,.q=q,.vector=vector,.cs=cs,
  .flags=flags,.blocking=blocking,.pending_debug=pending_debug,
#ifdef SYLE_WINDOWS_GUEST
  .user_ar=user_ar,
#endif
 };
 return true;
}
static bool firmware_timer_exit(const struct firmware_exit_frame *f){
 uint64_t dr7,event;if(!traced_rd(0x681a,&dr7)||!traced_rd(0x4016,&event))return false;
 bool resume;
#ifdef SYLE_FIRMWARE_DISK
 resume=fboot_preemption_resume(52,f->cs,f->flags,f->blocking,f->pending_debug,dr7,event,f->vector);
#else
 resume=fpr_resume(52,f->cs,f->flags,f->blocking,f->pending_debug,dr7,event,f->vector);
#endif
 log_text("OVMF.CLOCK_APIC preemption_resume_unchanged=");log_hex(resume);log_text(" dr7=");log_hex(dr7);log_text(" entry_event=");log_hex(event);log_text("\n");
 return resume; /* No instruction retirement for an asynchronous exit. */
}
static bool firmware_halt_exit(const struct firmware_exit_frame *f){
 (void)f;
#ifdef SYLE_FIRMWARE_HALT
#ifdef SYLE_RUNTIME_SMP
 if(firmware_vm.smp.handoff&&firmware_vm.bsp.legacy_pic.active&&!(f->flags&0x200)){
  if(f->len!=1||f->blocking||f->pending_debug||!wr(0x681e,f->rip+f->len))return false;
  firmware_vm.bsp_halted=true;
  return true;
 }
#endif
 bool ok=halt_dispatch();
 if(ok)perf_hlt(f->rip,f->flags);
 return ok;
#else
 return false;
#endif
}
static bool firmware_pause_exit(const struct firmware_exit_frame *f){
 (void)f;
#ifdef SYLE_FIRMWARE_PAUSE
 if(!pause_dispatch())return false;
#ifdef SYLE_WINDOWS_GUEST
 if((f->cs&3)==3)win_first_exit(&win_user_pause_seen,"WIN.USER_PAUSE retired_rip=",f->rip);
#endif
 return true;
#else
 return false;
#endif
}
static inline bool firmware_instruction_admit(uint64_t reason,const struct firmware_exit_frame *f){
 const uint64_t flags=f->flags,blocking=f->blocking,pending_debug=f->pending_debug;
 if((flags&(UINT64_C(1)<<8))||((flags&(UINT64_C(1)<<16))&&reason!=48)||
    (blocking&&!(reason==16&&blocking==1&&(flags&0x200)))||pending_debug){log_text("OVMF.CLOCK_APIC reject=instruction_state\n");return false;}
 return true;
}
static bool firmware_tsc_exit(uint64_t reason,const struct firmware_exit_frame *f){
 const uint64_t rip=f->rip,len=f->len,q=f->q,vector=f->vector;
 const uint64_t flags=f->flags,blocking=f->blocking,pending_debug=f->pending_debug;
  if(!clock_sync()||!irq_identity()||!tsc_source_ready())return false;
  struct fmm_memory m={.memory=&firmware_vm.memory};struct fat_exit e={.rip=rip,.qualification=q,.reason=reason,
   .rflags=flags,.blocking=blocking,.pending_debug=pending_debug,.vectoring=(uint32_t)vector};
  uint64_t ar,selector,event,primary;
  if(!rd(0x6800,&m.cr0)||!rd(0x6802,&m.cr3)||!rd(0x6804,&m.cr4)||!rd(0x2806,&m.efer)||
     !rd(0x6808,&m.cs_base)||!rd(0x4816,&ar)||!rd(0x0802,&selector)||
     !rd(0x681a,&e.dr7)||!rd(0x4016,&event)||event>UINT32_MAX||
     !rd(0x4002,&primary)||(reason==16&&!(primary&(1u<<12))))return false;
  m.cs_ar=(uint32_t)ar;m.cs_selector=(uint16_t)selector;e.entry_event=(uint32_t)event;
  log_text("OVMF.CLOCK_APIC ept_snapshot_ready cr0=");log_hex(m.cr0);log_text(" cr3=");log_hex(m.cr3);log_text(" cr4=");log_hex(m.cr4);log_text(" cs_ar=");log_hex(ar);log_text(" ept_caps=");log_hex(host_pool.bsp.host.caps.ept);log_text("\n");
  uint8_t bytes[15];size_t available=fmm_fetch(&m,rip,bytes);
  log_text("OVMF.TSC actual_bytes available=");log_hex(available);
  for(size_t i=0;i<available;i++){log_text(" byte=");log_hex(bytes[i]);}
  log_text(" len=");log_hex(len);log_text(" primary=");log_hex(primary);
  log_text(" cr4=");log_hex(m.cr4);log_text(" cs=");log_hex(selector);
  log_text(" flags=");log_hex(flags);log_text(" reference=");log_hex(firmware_vm.bsp.firmware_apic.reference);
  log_text(" origin=");log_hex(firmware_vm.tsc.origin);log_text(" last=");log_hex(firmware_vm.tsc.last);
  log_text(" epoch=");log_hex(firmware_vm.tsc.epoch);log_text(" cpu=");log_hex(firmware_vm.tsc.cpu);log_text("\n");
  if(!observation_ok())return false;
  struct ftsc_sample sample={.domain=host_pool.bsp.host.vmcs.page,.epoch=firmware_vm.bsp.firmware_apic.epoch,
   .reference=firmware_vm.bsp.firmware_apic.reference,.cpu=clock_source.properties.cpu,.source_admitted=tsc_source_ready()};
  enum fat_result result=ftsc_read(&firmware_vm.tsc,&sample,firmware_vm.bsp.native.gpr,&m,&e,(unsigned)len,true,0,pic_write);
  log_text("OVMF.TSC result=");log_hex((uint64_t)(int64_t)result);
  log_text(" eax=");log_hex(firmware_vm.bsp.native.gpr[0]);log_text(" edx=");log_hex(firmware_vm.bsp.native.gpr[3]);
  log_text(" terminal=");log_hex(firmware_vm.tsc.failed);log_text("\n");
  if(result==FAT_FATAL)mode_commit_failed();
  return result==FAT_COMMITTED;

}
struct firmware_bsp_msr_ctx {
 const struct firmware_exit_frame *f;
 uint64_t reason;
};
static bool firmware_bsp_msr_write(void *raw,uint32_t field,uint64_t value){
 const struct firmware_bsp_msr_ctx *c=raw;
#ifdef SYLE_WINDOWS_GUEST
 if(field==0x681e)value=x86_flat_user_next_ip(c->f->cs,c->f->user_ar,value);
#else
 (void)c;
#endif
 return wr(field,value)?true:mode_commit_failed();
}
static bool firmware_bsp_msr_gp(void *raw){
 const struct firmware_bsp_msr_ctx *c=raw;
#ifdef SYLE_WINDOWS_GUEST
 return c->f->len==2&&firmware_inject_gp(&firmware_vm.bsp,c->f->flags);
#elif defined(SYLE_NESTED_VMX)
 if(firmware_vm.nested_enabled&&firmware_vm.bsp.legacy_pic.active&&c->f->len==2&&
    !firmware_vm.bsp.irq_session.active_attempt&&!firmware_vm.bsp.halt.halted){
  return firmware_inject_gp(&firmware_vm.bsp,c->f->flags);
 }
 return false;
#else
 (void)c;
 return false;
#endif
}
static bool firmware_bsp_msr_efer_write(void *raw,uint64_t v){
 (void)raw;
 struct cpu_control_state n;
 uint64_t checked=v;
#ifdef SYLE_WINDOWS_GUEST
 if(cpu.extended_edx&(1u<<20))checked&=~UINT64_C(0x800);
#endif
 return fcp_efer_allowed(checked)&&de_mode_write(&firmware_vm.bsp.mode,FCM_EFER,v,&n)&&commit_mode(&n);
}
static bool firmware_bsp_msr_special_supported(void *raw,uint32_t msr){
 (void)raw;
 if(msr==0x17||msr==0x1b)return true;
 return false;
}
static bool firmware_bsp_msr_special_access(void *raw,const struct cpu_instruction *insn){
 const struct firmware_bsp_msr_ctx *c=raw;
 const uint32_t msr=(uint32_t)insn->gpr[2];
 const uint64_t rip=insn->rip,len=insn->length,reason=insn->reason,cs=c->f->cs;
 if(msr==0x17){
  struct fcp_result vendor,signature;uint64_t dr7,event;
  if(!fcats_query(&cpu,tsc_source_ready(),0,0,&vendor)||!fcats_query(&cpu,tsc_source_ready(),1,0,&signature)||
   !traced_rd(0x681a,&dr7)||!traced_rd(0x4016,&event)||dr7!=0x400||event)return false;
  bool intel=vendor.b==0x756e6547&&vendor.d==0x49656e69&&vendor.c==0x6c65746e;
  uint8_t bytes[15];size_t available=io_instruction_fetch(rip,bytes);
  io_instruction_diag(rip);
  if(!clock_sync())return false;
  bool accepted=fpid_apply(&firmware_vm.bsp.identity,signature.a,intel,firmware_vm.bsp.native.gpr,rip,(unsigned)len,
   (unsigned)(cs&3),(uint32_t)reason,bytes,available,true,0,pic_write);
  log_text("OVMF.CLOCK_APIC virtual_platform_id signature=");log_hex(signature.a);
  log_text(" intel=");log_hex(intel);log_text(" accepted=");log_hex(accepted);log_text("\n");
  return accepted;
 }
 if(msr==0x1b){
  if(len!=2||firmware_vm.bsp.firmware_apic.failed)return false;
  uint64_t value=(uint32_t)firmware_vm.bsp.native.gpr[0]|((uint64_t)(uint32_t)firmware_vm.bsp.native.gpr[3]<<32);
  struct fag_state staged=firmware_vm.bsp.firmware_apic.device;
  if(!fag_base(&staged,reason==32,&value))return false;
  if(!wr(0x681e,rip+len)){firmware_vm.bsp.firmware_apic.failed=true;return false;}
  firmware_vm.bsp.firmware_apic.device=staged;
  if(reason==31){firmware_vm.bsp.native.gpr[0]=(uint32_t)value;firmware_vm.bsp.native.gpr[3]=(uint32_t)(value>>32);}
  return true;
 }
 return false;
}
static bool firmware_msr_exit(uint64_t reason,const struct firmware_exit_frame *f){
 const uint64_t rip=f->rip,len=f->len,q=f->q,flags=f->flags;
 (void)q;(void)flags;
 if(!firmware_instruction_admit(reason,f))return false;
#ifdef SYLE_FIRMWARE_DISK
#ifdef SYLE_NESTED_VMX
 if(firmware_vm.nested_enabled&&reason==31&&nested_msr_supported(firmware_vm.bsp.native.gpr[2]))return nested_read_msr(firmware_vm.bsp.native.gpr,rip,len);
#endif
#ifdef SYLE_WINDOWS_GUEST
 if((reason==31||reason==32)&&len==2&&!q){
  uint32_t id=(uint32_t)firmware_vm.bsp.native.gpr[2];bool write=reason==32;
  uint64_t value=((uint64_t)(uint32_t)firmware_vm.bsp.native.gpr[3]<<32)|(uint32_t)firmware_vm.bsp.native.gpr[0];
  enum win_msr_result result;
  enum gpm_result pmu=gpm_guest_msr(&firmware_vm.bsp.native.pmu,firmware_vm.bsp.native.pmu_available,id,write,&value);
  if(pmu!=GPM_UNKNOWN)result=pmu==GPM_OK?WIN_MSR_VALID:WIN_MSR_INVALID;
  else if(id==0x277){
   if(write&&!win_types(value,true))return firmware_inject_gp(&firmware_vm.bsp,flags);
   if(write?!wr(0x2804,value):!rd(0x2804,&value))return false;
   result=WIN_MSR_VALID;
  }else{
   bool enabled=(firmware_vm.memory.win_msrs.default_type&0x800)!=0;
   result=win_model_msr(&firmware_vm.memory.win_msrs,id,write,&value);
   if(result==WIN_MSR_VALID&&write&&id>=0x200&&id<=0x2ff&&
      (enabled||(firmware_vm.memory.win_msrs.default_type&0x800))&&
      (!fwm_update_types(&firmware_vm.memory)||!FW_SHARED_INVEPT()
#ifdef SYLE_NESTED_VMX
       ||(firmware_vm.nested_enabled&&!nested_reset_ram_types())
#endif
      ))return false;
  }
  if(result==WIN_MSR_INVALID)return firmware_inject_gp(&firmware_vm.bsp,flags);
  if(result==WIN_MSR_VALID){
   if(!wr(0x681e,rip+len))return false;
   if(!write){firmware_vm.bsp.native.gpr[0]=(uint32_t)value;firmware_vm.bsp.native.gpr[3]=(uint32_t)(value>>32);}
   return true;
  }
 }
#endif
 if(reason==31&&(uint32_t)firmware_vm.bsp.native.gpr[2]==0xce){
#ifdef SYLE_WINDOWS_GUEST
  return len==2&&firmware_inject_gp(&firmware_vm.bsp,flags);
#else
  return firmware_inject_strict_gp(&firmware_vm,rip,(unsigned)len);
#endif
 }
 if((reason==31||reason==32)&&disk_linux_msr_supported((uint32_t)firmware_vm.bsp.native.gpr[2]))return disk_gs_msr(rip,(unsigned)reason,(unsigned)len);
#endif
 if(ftsc_handles(&firmware_vm.tsc,reason,(uint32_t)firmware_vm.bsp.native.gpr[2]))return firmware_tsc_exit(reason,f);
 if(len<1||len>15||rip>UINT64_MAX-len)return false;
 struct firmware_bsp_msr_ctx ctx={f,reason};
 const struct cpu_instruction insn={firmware_vm.bsp.native.gpr,rip,len,q,reason,firmware_vm.bsp.mode.cr4};
 const struct cpu_instruction_io io={&ctx,0,firmware_bsp_msr_write,firmware_bsp_msr_gp};
 const struct cpu_msr_binding binding={
  .extended=true,
  .efer=firmware_vm.bsp.mode.efer,
  .apic_base=0,
  .model=0,
  .extended_supported=firmware_bsp_msr_special_supported,
  .extended_access=firmware_bsp_msr_special_access,
  .microcode=0,
  .platform_id=0,
  .write_efer=firmware_bsp_msr_efer_write
 };
 return cpu_instruction_msr(&insn,&io,&binding);
}
static bool firmware_rdmsr_exit(const struct firmware_exit_frame *f){return firmware_msr_exit(31,f);}
static bool firmware_wrmsr_exit(const struct firmware_exit_frame *f){return firmware_msr_exit(32,f);}
static bool firmware_cr_exit(const struct firmware_exit_frame *f){
 const uint64_t rip=f->rip,len=f->len,q=f->q;
 if((q&15)==8){
  if(len>15)return false;
  return irq_cr8_access(rip,q,(unsigned)len,f->flags,f->blocking,f->pending_debug,(uint32_t)f->vector);
 }
 if(!firmware_instruction_admit(28,f)||len<1||len>15||rip>UINT64_MAX-len)return false;
  if(firmware_vm.bsp.mode.ia32e&&!disk_cr_encoding(rip,q,(unsigned)len))return false;
  unsigned cr=q&15,access=(q>>4)&3,reg=(q>>8)&15;
  if((q&~UINT64_C(0xf3f))||(cr!=0&&cr!=3&&cr!=4)||access>1)return false;
  if(access==0){uint64_t v;struct cpu_control_state n;if(!reg_read(reg,&v))return false;
   bool de_transition=cr==4&&((firmware_vm.bsp.mode.cr4^v)&8);
   if(de_transition){
    uint8_t bytes[15];size_t count=io_instruction_fetch(rip,bytes);uint64_t hw0,hw4,shadow0,shadow4,mask0,mask4;
    uint64_t expected_mask=UINT64_MAX;
#ifdef SYLE_WINDOWS_GUEST
    if(firmware_vm.bsp.native_paging)expected_mask&=~UINT64_C(0x80);
#endif
    io_instruction_diag(rip);
    if(!firmware_vm.bsp.irq_session.ready||!irq_identity()||!fboot_cr_encoding(q,(unsigned)len,bytes,count)||!rd(0x6800,&hw0)||!rd(0x6804,&hw4)||
     !rd(0x6004,&shadow0)||!rd(0x6006,&shadow4)||!rd(0x6000,&mask0)||!rd(0x6002,&mask4)||
     mask0!=UINT64_MAX||mask4!=expected_mask||shadow0!=firmware_vm.bsp.mode.cr0||((shadow4&mask4)|(hw4&~mask4))!=firmware_vm.bsp.mode.cr4||
     hw0!=(firmware_vm.bsp.mode.cr0|(host_pool.bsp.host.caps.cr0_fixed0&~UINT64_C(0x80000001)))||hw4!=(firmware_vm.bsp.mode.cr4|0x2000))return false;
    log_text("OVMF.IRQ DE_config actual_hw4=");log_hex(hw4);log_text(" shadow4=");log_hex(shadow4);
    log_text(" host_edx=");log_hex(cpu.basic_edx);log_text(" fixed1=");log_hex(host_pool.bsp.host.caps.cr4_fixed1);log_text(" all_MOVDR_failstop\n");
   }
   if(!de_mode_write(&firmware_vm.bsp.mode,cr==0?FCM_CR0:(cr==3?FCM_CR3:FCM_CR4),v,&n))return false;
#ifdef SYLE_WINDOWS_GUEST
   /* A CR3 reload changes only the page-table root. VPID is disabled, so
    * VM entry invalidates the guest translations even for a same-root reload. */
   if(cr==3){
    if(!wr(0x6802,n.cr3))return mode_commit_failed();
    firmware_vm.bsp.mode.cr3=n.cr3;
   }else
#endif
   if(!commit_mode(&n))return false;
   if(de_transition){uint64_t hw,shadow;if(!rd(0x6804,&hw)||!rd(0x6006,&shadow)||hw!=(v|0x2000)||shadow!=v)return mode_commit_failed();
    log_text("OVMF.IRQ DE_config readback_hw4=");log_hex(hw);log_text(" shadow4=");log_hex(shadow);log_text(" ISR=");log_hex(firmware_vm.bsp.irq_session.owner.in_service);log_text(" pending=");log_hex(firmware_vm.bsp.irq_session.owner.pending);log_text(" configuration_only\n");}
  }
  else if(!reg_write(reg,cr==0?firmware_vm.bsp.mode.cr0:(cr==3?firmware_vm.bsp.mode.cr3:firmware_vm.bsp.mode.cr4)))return false;


 uint64_t next=rip+len;
#ifdef SYLE_WINDOWS_GUEST
 next=x86_flat_user_next_ip(f->cs,f->user_ar,next);
#endif
 if(!wr(0x681e,next))return mode_commit_failed();
 return true;
}
static bool firmware_io_exit(const struct firmware_exit_frame *f){
 const uint64_t reason=30,rip=f->rip,len=f->len,q=f->q,vector=f->vector,cs=f->cs;
 const uint64_t flags=f->flags,blocking=f->blocking,pending_debug=f->pending_debug;
#if defined(SYLE_FIRMWARE_CONSOLE) && defined(SYLE_FIRMWARE_DISK)
 bool handled;bool ok=dispatch_retiring_io(rip,q,len,&handled);
 if(handled)return ok;
#endif
 if(!firmware_instruction_admit(reason,f)||len<1||len>15||rip>UINT64_MAX-len)return false;
  unsigned port=(unsigned)((q>>16)&0xffff);
#ifdef SYLE_FIRMWARE_CONSOLE
#ifdef SYLE_FIRMWARE_DISK
#ifdef SYLE_GUEST_SMP
  if(port==0x22||port==0x23)return linux_imcr_io(firmware_vm.bsp.native.gpr,rip,q,len);
  if(port==0x4d0||port==0x4d1){
   unsigned chip=port-0x4d0;
   if((q&0xffff)!=0&&(q&0xffff)!=8)return false;
   if((uint16_t)firmware_vm.bsp.native.gpr[3]!=port)return false;
   if(q&8)firmware_vm.bsp.native.gpr[0]=(firmware_vm.bsp.native.gpr[0]&~UINT64_C(255))|firmware_vm.smp.elcr[chip];
   else{
    uint8_t programmed=firmware_vm.bsp.native.gpr[0]&(chip?0xde:0xf8);
    /* The current UART and disk routes have no programmable ELCR mode. */
    if(!chip&&(programmed&0x30))return false;
    firmware_vm.smp.elcr[chip]=programmed;
   }
   return wr(0x681e,rip+len);
  }
#endif
#ifdef SYLE_WINDOWS_GUEST
  if(port==0x60||(port==0x64&&((q&8)||(uint8_t)firmware_vm.bsp.native.gpr[0]!=0xfe)))
   return !(cs&3)&&win_ps2_io(firmware_vm.bsp.native.gpr,rip,q,len);
#endif
  bool legacy_intercept_db=true;
#ifdef SYLE_WINDOWS_GUEST
  legacy_intercept_db=!win_irq_active();
#endif
  if(port==0x80||(port>=0x3f8&&port<=0x3ff)||(port>=0x2f8&&port<=0x2ff)||(port>=0x3e8&&port<=0x3ef)||(port>=0x2e8&&port<=0x2ef))return disk_legacy_io(&firmware_vm,host_pool.bsp.host.caps.primary,legacy_intercept_db,rip,q,(unsigned)len,flags);
  if(port==0x40||(port==0x43&&((uint8_t)firmware_vm.bsp.native.gpr[0]>>6)!=2))return disk_legacy_io(&firmware_vm,host_pool.bsp.host.caps.primary,legacy_intercept_db,rip,q,(unsigned)len,flags);
  if((port==0x20||port==0x21||port==0xa0||port==0xa1)&&(firmware_vm.bsp.legacy_pic.active||(!(q&8)&&port==0x20&&(uint8_t)firmware_vm.bsp.native.gpr[0]==0x11&&firmware_vm.bsp.irq_session.ready&&firmware_vm.bsp.irq_session.owner.masked)))return disk_legacy_io(&firmware_vm,host_pool.bsp.host.caps.primary,legacy_intercept_db,rip,q,(unsigned)len,flags);
  if(port==0x61||port==0x42||(port==0x43&&((uint8_t)firmware_vm.bsp.native.gpr[0]>>6)==2))return disk_pit2_io(rip,q,(unsigned)len);
#ifdef SYLE_FIRMWARE_PERSISTENT
  if(pci_pt_address(port,true))return pci_pt_cpu_io(firmware_vm.bsp.native.gpr,rip,q,(unsigned)len);
  if(port>=0xcfc&&port<=0xcff){
   uint32_t pt_dev=firmware_vm.devices.state->pci.pci.address&0x80ffff00u;
   if(pt_dev==0x80001000u||pt_dev==0x80002000u||pt_dev==0x80002800u||pt_dev==0x80003000u||
      (pt_dev>=0x80004000u&&pt_dev<=0x8000a000u&&(pt_dev&0x700u)==0)||pt_dev==0x8000f800u)
    return pci_pt_cpu_config((firmware_vm.devices.state->pci.pci.address>>11)&31u,firmware_vm.bsp.native.gpr,rip,q,(unsigned)len);
  }
#endif
#endif
  if(fcon_port(&firmware_vm.devices.state->console,(uint16_t)port))return console_dispatch(rip,q,(unsigned)len);
  if(port>=0xcfc&&port<=0xcff&&(firmware_vm.devices.state->pci.pci.address&0x80ffff00)==0x80003800)
   return console_config(rip,q,(unsigned)len);
#endif
  if(port==0x510||port==0x511||(port>=0x514&&port<=0x51b))return fwcfg_dispatch(rip,q,(unsigned)len,flags,blocking,pending_debug,vector);
  if(port==0x70||port==0x71)
   return firmware_cmos_port(firmware_vm.bsp.native.gpr,port,rip,q,(unsigned)len,cs,flags,blocking,pending_debug,vector,true);
  if(port==0x20||port==0x21||port==0xa0||port==0xa1){
   uint64_t flags;if(!rd(0x6820,&flags))return false;
   /* vdev commits RIP via fmg_commit_rip; do not advance it a second time below. */
   return syle_vm_ctx_handle_pio(firmware_vm.vm_handle,0,
    rip,q,(uint32_t)len,(uint8_t)(cs&3),(uint32_t)reason,
    &firmware_vm.bsp.native.gpr[0],firmware_vm.bsp.native.gpr[3],0,flags,0,fmg_commit_rip);
  }
  if(!clock_sync())return false;
  uint64_t io_ar;if(!traced_rd(0x4816,&io_ar)||
   (io_ar&0x6000)!=0x2000){
   log_text("OVMF.CLOCK_APIC reject=io_operand_default\n");return false;
  }
  uint8_t io_bytes[15];unsigned io_available=(unsigned)io_instruction_fetch(rip,io_bytes);
  uint64_t before=firmware_vm.bsp.native.gpr[0];bool accepted=fpp_io(&firmware_vm.devices.state->pci,firmware_vm.bsp.native.gpr,rip,(unsigned)(cs&3),q,(unsigned)len,firmware_vm.bsp.firmware_apic.epoch,firmware_vm.bsp.firmware_apic.reference,io_bytes,io_available,true,0,pic_write);
if(!firmware_vm.trace_quiet || !accepted){
  log_text("OVMF.CLOCK_APIC pci_cycle port=");log_hex(port);log_text(" q=");log_hex(q);
  log_text(" config_address=");log_hex(firmware_vm.devices.state->pci.pci.address);log_text(" before_rax=");log_hex(before);
  log_text(" after_rax=");log_hex(firmware_vm.bsp.native.gpr[0]);log_text(" accepted=");log_hex(accepted);log_text("\n");
 }
  if(!accepted){io_instruction_diag(rip);return false;}
if(!firmware_vm.trace_quiet){
  log_text("OVMF.CLOCK_APIC pm_state base=");log_hex(firmware_vm.devices.state->pci.pm.pmba);log_text(" enabled=");log_hex(firmware_vm.devices.state->pci.pm.enable);log_text(" ticks=");log_hex(firmware_vm.devices.state->pci.pm.ticks);log_text(" status=");log_hex(firmware_vm.devices.state->pci.pm.timer_status);log_text("\n");
 }
  return true; /* fpp committed RIP exactly once. */

}
static bool firmware_mmio_exit(const struct firmware_exit_frame *f){
 if(!firmware_instruction_admit(48,f))return false;
 const uint64_t rip=f->rip,q=f->q,vector=f->vector;
  if(firmware_vm.bsp.firmware_apic.device.lint0_extint_deasserted&&!flq_pic_quiet(&firmware_vm.devices.state->pic)){
   log_text("OVMF.CLOCK_APIC reject=lint0_pic_not_quiet\n");return false;
  }
  struct fmm_memory m={.memory=&firmware_vm.memory,.advanced_ept_info=!!(host_pool.bsp.host.caps.ept&(UINT64_C(1)<<22))};struct fat_exit e={.rip=rip,.qualification=q,.reason=48,.vectoring=(uint32_t)vector};
  uint64_t ar,selector,event;struct fcp_result cpu_result;
  if(!traced_rd(0x6800,&m.cr0)||!traced_rd(0x6802,&m.cr3)||!traced_rd(0x6804,&m.cr4)||!traced_rd(0x2806,&m.efer)||
   !traced_rd(0x6808,&m.cs_base)||!traced_rd(0x4816,&ar)||!traced_rd(0x0802,&selector)||!traced_rd(0x681c,&e.rsp)||
   !traced_rd(0x680c,&e.ds_base)||!traced_rd(0x6806,&e.es_base)||!traced_rd(0x680a,&e.ss_base)||
   !traced_rd(0x640a,&e.linear)||!traced_rd(0x2400,&e.physical)||!traced_rd(0x6820,&e.rflags)||
   !traced_rd(0x4824,&e.blocking)||!traced_rd(0x6822,&e.pending_debug)||!traced_rd(0x681a,&e.dr7)||!traced_rd(0x4016,&event))return false;
  if(!fcats_query(&cpu,tsc_source_ready(),1,0,&cpu_result)){log_text("OVMF.CLOCK_APIC reject=cpu_query\n");return false;}
  m.cs_ar=(uint32_t)ar;m.cs_selector=(uint16_t)selector;e.entry_event=(uint32_t)event;
#ifdef SYLE_FIRMWARE_PERSISTENT
  if(pci_pt_address(e.physical,false))return pci_pt_cpu_mmio(&m,&e,firmware_vm.bsp.native.gpr,0);
#endif
  log_text("OVMF.CLOCK_APIC ept_snapshot_ready cr0=");log_hex(m.cr0);log_text(" cr3=");log_hex(m.cr3);log_text(" cr4=");log_hex(m.cr4);log_text(" cs_ar=");log_hex(ar);log_text(" ept_caps=");log_hex(host_pool.bsp.host.caps.ept);log_text("\n");
#ifdef SYLE_WINDOWS_GUEST
  if((e.physical&~UINT64_C(4095))==0xfec00000)return win_irq_mmio(&m,&e,0xfec00000,firmware_vm.bsp.native.gpr);
  if((e.rip>>63)&&(e.physical&~UINT64_C(4095))==0xfee00000){
   if(!win_irq_handoff())return false;
#ifdef SYLE_GUEST_SMP
   firmware_vm.smp.handoff=true;
   if(e.physical==0xfee00300||e.physical==0xfee00310)return firmware_icr(&m,&e);
#endif
   return win_irq_mmio(&m,&e,0xfee00000,firmware_vm.bsp.native.gpr);
  }
#endif
#if defined(SYLE_GUEST_SMP) || defined(SYLE_WINDOWS_GUEST)
  if((e.physical&~UINT64_C(4095))==0xfed00000)return firmware_hpet_mmio(&m,&e,firmware_vm.bsp.native.gpr);
#endif
#ifdef SYLE_GUEST_SMP
  if(e.physical==0xfee00300||e.physical==0xfee00310)return firmware_icr(&m,&e);
  if((firmware_vm.smp.handoff||(e.rip>>63&&e.physical==0xfee000f0))&&
     e.physical>=0xfee00000&&e.physical<0xfee01000)return linux_bsp_mmio(&m,&e);
#endif
  if(!clock_sync())return false;
  if(firmware_vm.bsp.irq_session.ready){log_text("OVMF.IRQ live_owner last=");log_hex(firmware_vm.bsp.irq_session.owner.last);log_text(" deadline=");log_hex(firmware_vm.bsp.irq_session.owner.deadline_bus);log_text(" following_legacy_fields_are_retired_snapshot\n");}
  log_text("OVMF.CLOCK_APIC before_mmio svr=");log_hex(firmware_vm.bsp.firmware_apic.device.apic.irq.svr);
  log_text(" reference=");log_hex(firmware_vm.bsp.firmware_apic.reference);log_text(" origin=");log_hex(firmware_vm.bsp.firmware_apic.clock.timer.origin);
  log_text(" timer_last=");log_hex(firmware_vm.bsp.firmware_apic.clock.timer.last);log_text(" deadline_bus=");log_hex(firmware_vm.bsp.firmware_apic.clock.timer.deadline_bus);
  log_text(" period_bus=");log_hex(firmware_vm.bsp.firmware_apic.clock.timer.period_bus);log_text(" divisor=");log_hex(firmware_vm.bsp.firmware_apic.clock.timer.divisor);log_text("\n");
  log_text("OVMF.CLOCK_APIC lint0_quiet_profile=");log_hex(firmware_vm.bsp.firmware_apic.device.lint0_extint_deasserted);
  log_text(" lint1_nmi_quiet_profile=");log_hex(firmware_vm.bsp.firmware_apic.device.lint1_nmi_deasserted);
  log_text(" pic_master=");log_hex(firmware_vm.devices.state->pic.master);log_text(" slave=");log_hex(firmware_vm.devices.state->pic.slave);
  log_text(" master_phase=");log_hex(firmware_vm.devices.state->pic.chip[0].phase);log_text(" slave_phase=");log_hex(firmware_vm.devices.state->pic.chip[1].phase);log_text("\n");
#ifdef SYLE_FIRMWARE_CODE_ROM
  if(fwl_contains(&firmware_vm.memory.layout.code,e.physical,1)){
   io_instruction_diag(rip);
   enum fat_result result=fcode_mmio(&firmware_vm.rom.code,firmware_vm.bsp.native.gpr,&m,&e,true,0,pic_write);
   log_text("OVMF.CODE_ROM result=");log_hex((uint64_t)(int64_t)result);
   log_text(" address=");log_hex(firmware_vm.rom.code.address);log_text(" original=");log_hex(firmware_vm.rom.code.original);
   log_text(" stage=");log_hex(firmware_vm.rom.code.stage);log_text(" terminal=");log_hex(firmware_vm.rom.code.failed);
   log_text(" immutable_backing_no_flash_write\n");
   if(result==FAT_FATAL)mode_commit_failed();
   return result==FAT_COMMITTED;
  }
#endif
  /* Diagnostic stop only: do not complete/ignore the CODE write or change
   * EPT, guest page tables, flags, RIP, GPR, or any virtual device state. */
  if(e.physical==UINT64_C(0xffc84010)){
   struct fmm_code_diagnostic d;
   io_instruction_diag(rip);
   log_text("OVMF.CODE_DIAG gla=");log_hex(e.linear);log_text(" gpa=");log_hex(e.physical);
   log_text(" rax=");log_hex(firmware_vm.bsp.native.gpr[0]);log_text(" ds=");log_hex(e.ds_base);
   log_text(" flags=");log_hex(e.rflags);log_text(" vectoring=");log_hex(e.vectoring);log_text("\n");
   for(unsigned i=0;i<15;i++){log_text("OVMF.CODE_DIAG gpr_index=");log_hex(i);log_text(" value=");log_hex(firmware_vm.bsp.native.gpr[i]);log_text("\n");}
   if(fmm_diagnose_code_write(&m,e.linear,e.physical,&d)){
    log_text("OVMF.CODE_DIAG mode=");log_hex(d.walk.mode_ok);log_text(" canonical=");log_hex(d.walk.canonical);
    log_text(" read_ok=");log_hex(d.walk.read_ok);log_text(" read_gpa=");log_hex(d.walk.read_gpa);
    log_text(" read_attrs=");log_hex(d.walk.read_attributes);log_text(" write_ok=");log_hex(d.walk.write_ok);
    log_text(" write_gpa=");log_hex(d.walk.write_gpa);log_text(" write_attrs=");log_hex(d.walk.write_attributes);
    log_text(" code_owner=");log_hex(d.code_backing_ok);log_text(" byte_ok=");log_hex(d.byte_ok);
    log_text(" original=");log_hex(d.original);log_text(" backing_stop=");log_hex(d.walk.backing_stop);
    log_text(" walk_stop=");log_hex(d.walk.stop);log_text("\n");
    for(unsigned i=0;i<d.walk.ept_count;i++){log_text("OVMF.CODE_DIAG ept_level=");log_hex(i);log_text(" permissions=");log_hex(d.walk.ept_permissions[i]);log_text(" match=");log_hex(d.walk.ept_matches[i]);log_text("\n");}
    for(unsigned i=0;i<d.walk.count;i++){log_text("OVMF.CODE_DIAG pt_level=");log_hex(i);log_text(" table_gpa=");log_hex(d.walk.entries[i].table_gpa);log_text(" entry_gpa=");log_hex(d.walk.entries[i].entry_gpa);log_text(" value=");log_hex(d.walk.entries[i].value);log_text("\n");}
   }
   log_text("OVMF.CODE_DIAG stop_only_no_store_no_commit\n");
   return false;
  }
  if(fwl_contains(&firmware_vm.memory.layout.vars,e.physical,1)){
   io_instruction_diag(rip);
   struct fvr_trace rom_trace;
   enum fat_result rom_result=fvr_mmio_traced(&firmware_vm.rom.vars,firmware_vm.bsp.native.gpr,&m,&e,true,0,pic_write,&rom_trace);
   log_text("OVMF.CACHE_KVM ROM_trace stage=");log_hex(rom_trace.stage);
   log_text(" available=");log_hex(rom_trace.available);log_text(" width=");log_hex(rom_trace.width);
   log_text(" write=");log_hex(rom_trace.write);log_text(" linear=");log_hex(rom_trace.linear);
   log_text(" value=");log_hex(rom_trace.value);log_text(" dr7=");log_hex(e.dr7);
   log_text(" entry_event=");log_hex(e.entry_event);log_text(" ds=");log_hex(e.ds_base);
   log_text(" es=");log_hex(e.es_base);log_text(" ss=");log_hex(e.ss_base);log_text("\n");
   if(rom_result==FAT_REJECTED){
    struct fmm_vars_diagnostic d;
    if(fmm_diagnose_vars_write(&m,e.linear,e.physical,&d)){
     log_text("OVMF.CACHE_KVM ROM_walk mode=");log_hex(d.mode_ok);log_text(" canonical=");log_hex(d.canonical);
     log_text(" read_ok=");log_hex(d.read_ok);log_text(" read_gpa=");log_hex(d.read_gpa);
     log_text(" read_attrs=");log_hex(d.read_attributes);log_text(" write_ok=");log_hex(d.write_ok);
     log_text(" write_gpa=");log_hex(d.write_gpa);log_text(" write_attrs=");log_hex(d.write_attributes);
     log_text(" backing_ok=");log_hex(d.vars_backing_ok);log_text(" backing_stop=");log_hex(d.backing_stop);
     log_text(" stop=");log_hex(d.stop);log_text("\n");
     for(unsigned i=0;i<d.ept_count;i++){
      log_text("OVMF.CACHE_KVM ROM_EPT level=");log_hex(i);log_text(" permission_bits=");log_hex(d.ept_permissions[i]);
      log_text(" expected_match=");log_hex(d.ept_matches[i]);log_text("\n");
     }
     for(unsigned i=0;i<d.count;i++){
      log_text("OVMF.CACHE_KVM ROM_PTE level=");log_hex(i);log_text(" table_gpa=");log_hex(d.entries[i].table_gpa);
      log_text(" entry_gpa=");log_hex(d.entries[i].entry_gpa);log_text(" value=");log_hex(d.entries[i].value);log_text("\n");
     }
    }
   }
   if(rom_result==FAT_REJECTED){
    bool admission=dirty_admit();
    rom_result=fvdt_apply(&firmware_vm.rom.vars_dirty,&firmware_vm.rom.vars,firmware_vm.bsp.native.gpr,&m,&e,
      admission,admission,0,cache_sample,dirty_cas,pic_write);
    log_text("OVMF.CACHE_KVM ROM_dirty admission=");log_hex(admission);
    log_text(" result=");log_hex((uint64_t)(int64_t)rom_result);
    log_text(" consumed=");log_hex(firmware_vm.rom.vars_dirty.transaction.consumed);
    log_text(" CAS_confirmed=");log_hex(firmware_vm.rom.vars_dirty.transaction.dirty_changed);
    log_text(" complete=");log_hex(firmware_vm.rom.vars_dirty.transaction.complete);
    log_text(" terminal=");log_hex(firmware_vm.rom.vars_dirty.transaction.failed);
    log_text(" failed_effect_not_rolled_back\n");
   }
   if(rom_result==FAT_FATAL){firmware_vm.bsp.firmware_apic.failed=true;if(firmware_vm.bsp.irq_session.ready){firmware_vm.bsp.irq_session.failed=true;fti_quarantine(&firmware_vm.bsp.irq_session.owner);}else firmware_vm.bsp.firmware_apic.clock.timer.terminal=true;}
   log_text("OVMF.CACHE_KVM vars_ROM_probe result=");log_hex((uint64_t)(int64_t)rom_result);
   log_text(" address=");log_hex(firmware_vm.rom.vars.address);log_text(" original=");log_hex(firmware_vm.rom.vars.original);
   log_text(" stage=");log_hex(firmware_vm.rom.vars.stage);log_text(" terminal=");log_hex(firmware_vm.rom.vars.failed);
   log_text(" immutable_backing_no_flash_write\n");
   return rom_result==FAT_COMMITTED;
  }
  if(e.physical==UINT64_C(0xfed40000)){
   io_instruction_diag(rip);
   uint64_t before_rax=firmware_vm.bsp.native.gpr[0];
   enum fat_result tpm_result=ftt_mmio(&firmware_vm.bsp.tpm_absent,firmware_vm.bsp.native.gpr,&m,&e,true,0,pic_write);
   if(tpm_result==FAT_FATAL){firmware_vm.bsp.firmware_apic.failed=true;if(firmware_vm.bsp.irq_session.ready){firmware_vm.bsp.irq_session.failed=true;fti_quarantine(&firmware_vm.bsp.irq_session.owner);}else firmware_vm.bsp.firmware_apic.clock.timer.terminal=true;}
   log_text("OVMF.CACHE_KVM tpm_absent_byte result=");log_hex((uint64_t)(int64_t)tpm_result);
   log_text(" before_rax=");log_hex(before_rax);log_text(" after_rax=");log_hex(firmware_vm.bsp.native.gpr[0]);
   log_text(" terminal=");log_hex(firmware_vm.bsp.tpm_absent.failed);log_text(" no_TPM_security_claim\n");
   return tpm_result==FAT_COMMITTED;
  }
  if(firmware_vm.bsp.irq_session.ready){
#ifdef SYLE_FIRMWARE_HALT
   bool halt_was_in_service=firmware_vm.bsp.irq_session.owner.in_service;
#endif
   enum fat_result ir=fiap_mmio(&firmware_vm.bsp.firmware_apic.device,&firmware_vm.bsp.irq_session,firmware_vm.bsp.native.gpr,&m,&e,0,pic_write);
   if(ir==FAT_REJECTED&&e.physical==UINT64_C(0xfee00320)){
    irq_lvt_diagnose(&m,&e);
    bool admitted=irq_identity()&&observation_ok();
    ir=firmware_irq_lvt_write(true,&firmware_vm.bsp.firmware_apic.device,&firmware_vm.bsp.irq_session,firmware_vm.bsp.native.gpr,&m,&e,admitted,0,irq_write);
    log_text("OVMF.IRQ LVT_same_result=");log_hex((uint64_t)(int64_t)ir);
    log_text(" admitted=");log_hex(admitted);log_text(" last=");log_hex(firmware_vm.bsp.irq_session.owner.last);
    log_text(" deadline=");log_hex(firmware_vm.bsp.irq_session.owner.deadline_bus);log_text(" pending=");log_hex(firmware_vm.bsp.irq_session.owner.pending);
    log_text(" ISR=");log_hex(firmware_vm.bsp.irq_session.owner.in_service);log_text(" terminal=");log_hex(firmware_vm.bsp.irq_session.owner.terminal);log_text("\n");
   }
#ifdef SYLE_FIRMWARE_HALT
   if(ir==FAT_COMMITTED&&e.physical==UINT64_C(0xfee000b0)&&halt_was_in_service&&
      !firmware_vm.bsp.irq_session.owner.in_service&&firmware_vm.bsp.halt.wakeups>firmware_vm.bsp.halt_last_eoi_wake){
    firmware_vm.bsp.halt_last_eoi_wake=firmware_vm.bsp.halt.wakeups;firmware_vm.bsp.halt_eois++;
    log_text("OVMF.HLT wake_EOI wakeups=");log_hex(firmware_vm.bsp.halt.wakeups);
    log_text(" eois=");log_hex(firmware_vm.bsp.halt_eois);log_text(" rip=");log_hex(e.rip);log_text(" committed_guest_EOI\n");
   }
#endif
   log_text("OVMF.IRQ mmio result=");log_hex((uint64_t)(int64_t)ir);
   log_text(" gpa=");log_hex(e.physical);log_text(" pending=");log_hex(firmware_vm.bsp.irq_session.owner.pending);
   log_text(" ISR=");log_hex(firmware_vm.bsp.irq_session.owner.in_service);log_text("\n");
   return ir==FAT_COMMITTED;
  }
  struct fat_trace trace;
  enum fat_result result=fct_mmio_traced(&firmware_vm.bsp.firmware_apic,firmware_vm.bsp.native.gpr,&m,&e,cpu_result.c,cpu_result.d,true,0,pic_write,&trace);
  log_text("OVMF.CLOCK_APIC decode stage=");log_hex(trace.stage);log_text(" width=");log_hex(trace.width);log_text(" reg=");log_hex(trace.reg);log_text(" write=");log_hex(trace.write);log_text(" value=");log_hex(trace.store_value);log_text(" lvt=");log_hex(trace.lvt);log_text(" initial=");log_hex(trace.initial);log_text(" armed=");log_hex(trace.armed);log_text("\n");
  log_text("OVMF.CLOCK_APIC mmio_result=");log_hex((uint64_t)(int64_t)result);log_text(" cs_ar=");log_hex(ar);log_text(" ept_caps=");log_hex(host_pool.bsp.host.caps.ept);log_text(" gla=");log_hex(e.linear);log_text("\n");
  if(result==FAT_REJECTED&&trace.stage==3&&e.physical>=UINT64_C(0xfee00000)&&
     e.physical<UINT64_C(0xfee01000)&&e.physical!=UINT64_C(0xfee00020)){
   log_text("OVMF.CACHE_KVM APIC_other_rejection read_only_walk\n");
   apic_id_diagnose(&m,&e); /* Generic owned walk; ID-tagged fields identify reuse. */
   if(e.physical==UINT64_C(0xfee000f0)){
    bool admission=dirty_admit();
    result=fsdt_apply(&firmware_vm.bsp.apic_svr_dirty,&firmware_vm.bsp.firmware_apic,firmware_vm.bsp.native.gpr,&m,&e,cpu_result.c,cpu_result.d,
       admission,admission,0,cache_sample,dirty_cas,pic_write);
    log_text("OVMF.CACHE_KVM APIC_SVR_dirty admission=");log_hex(admission);
    log_text(" result=");log_hex((uint64_t)(int64_t)result);
    log_text(" consumed=");log_hex(firmware_vm.bsp.apic_svr_dirty.consumed);
    log_text(" CAS_confirmed=");log_hex(firmware_vm.bsp.apic_svr_dirty.dirty_known);
    log_text(" complete=");log_hex(firmware_vm.bsp.apic_svr_dirty.complete);
    log_text(" terminal=");log_hex(firmware_vm.bsp.apic_svr_dirty.failed);
    log_text(" svr=");log_hex(firmware_vm.bsp.firmware_apic.device.apic.irq.svr);
    log_text(" timer_last=");log_hex(firmware_vm.bsp.firmware_apic.clock.timer.last);
    log_text(" deadline_bus=");log_hex(firmware_vm.bsp.firmware_apic.clock.timer.deadline_bus);
    log_text(" timer_terminal=");log_hex(firmware_vm.bsp.firmware_apic.clock.timer.terminal);
    log_text(" failed_effect_not_rolled_back\n");
   }
  }
  if(result==FAT_REJECTED&&trace.stage==3&&e.physical==UINT64_C(0xfee00020)){
   apic_id_diagnose(&m,&e);
   bool admission=dirty_admit(); /* Same fixed EPT, VPID-off, exclusive-vCPU contract. */
   result=faat_apply(&firmware_vm.bsp.apic_accessed,&firmware_vm.bsp.firmware_apic,firmware_vm.bsp.native.gpr,&m,&e,cpu_result.c,cpu_result.d,
      admission,admission,0,cache_sample,accessed_cas,pic_write);
   log_text("OVMF.CACHE_KVM APIC_ID_accessed admission=");log_hex(admission);
   log_text(" result=");log_hex((uint64_t)(int64_t)result);
   log_text(" consumed=");log_hex(firmware_vm.bsp.apic_accessed.consumed);
   log_text(" CAS_confirmed=");log_hex(firmware_vm.bsp.apic_accessed.accessed_known);
   log_text(" complete=");log_hex(firmware_vm.bsp.apic_accessed.complete);
   log_text(" terminal=");log_hex(firmware_vm.bsp.apic_accessed.failed);
   log_text(" rax=");log_hex(firmware_vm.bsp.native.gpr[0]);
   log_text(" failed_effect_not_rolled_back\n");
  }
  if(e.physical==UINT64_C(0xfee003e0)){
   log_text("OVMF.CACHE_KVM virtual_divider_transition result=");log_hex((uint64_t)(int64_t)result);
   log_text(" dcr=");log_hex(firmware_vm.bsp.firmware_apic.clock.dcr);log_text(" divisor=");log_hex(firmware_vm.bsp.firmware_apic.clock.timer.divisor);
   log_text(" initial=");log_hex(firmware_vm.bsp.firmware_apic.clock.timer.initial);log_text(" last=");log_hex(firmware_vm.bsp.firmware_apic.clock.timer.last);
   log_text(" period_bus=");log_hex(firmware_vm.bsp.firmware_apic.clock.timer.period_bus);log_text(" deadline_bus=");log_hex(firmware_vm.bsp.firmware_apic.clock.timer.deadline_bus);
   log_text(" terminal=");log_hex(firmware_vm.bsp.firmware_apic.clock.timer.terminal);log_text(" explicit_Syle_nondefault_contract\n");
  }
  return result==FAT_COMMITTED;

}
static bool firmware_bsp_cpuid_query(void *ctx,uint32_t leaf,uint32_t subleaf,struct cpu_cpuid_result *out){
 (void)ctx;
 struct fcp_result r;
 if(!fcats_query(&cpu,tsc_source_ready(),leaf,subleaf,&r))return false;
#ifdef SYLE_GUEST_SMP
#ifdef SYLE_TRACE_L1_LATENCY
 if(!l1_latency_cpuid(0,leaf,subleaf,&r))
#endif
 firmware_cpu_identity(leaf,subleaf,0,&r);
#endif
#ifdef SYLE_NESTED_VMX
 if(firmware_vm.nested_enabled&&leaf==1)r.c|=1u<<5;
#endif
#ifdef SYLE_WINDOWS_GUEST
 win_report_cpu_identity(&win_identity,leaf,&r);
 win_xstate_cpuid(leaf,subleaf,firmware_vm.bsp.native.extra_cr4,firmware_vm.bsp.mode.cr4,&r);
 if(leaf==10&&firmware_vm.bsp.native.pmu_available)
  r=(struct fcp_result){GPM_CPUID_EAX,GPM_CPUID_EBX,0,0};
#endif
 *out=(struct cpu_cpuid_result){r.a,r.b,r.c,r.d};
 log_text("OVMF.CLOCK_APIC CPUID minimal startup profile\n");
 return true;
}
static bool firmware_bsp_cpuid_write(void *ctx,uint32_t field,uint64_t value){
 const struct firmware_exit_frame *f=ctx;
#ifdef SYLE_WINDOWS_GUEST
 if(field==0x681e)value=x86_flat_user_next_ip(f->cs,f->user_ar,value);
#else
 (void)f;
#endif
 return wr(field,value)?true:mode_commit_failed();
}
static bool firmware_cpuid_exit(const struct firmware_exit_frame *f){
 const uint64_t rip=f->rip,len=f->len;
 if(!firmware_instruction_admit(10,f)||len!=2||rip>UINT64_MAX-len)return false;
 const struct cpu_instruction insn={firmware_vm.bsp.native.gpr,rip,len,f->q,10,firmware_vm.bsp.mode.cr4};
 const struct cpu_instruction_io io={(void *)f,0,firmware_bsp_cpuid_write,0};
 if(!cpu_instruction_cpuid(&insn,&io,firmware_bsp_cpuid_query))return false;
#ifdef SYLE_WINDOWS_GUEST
 if((f->cs&3)==3)win_first_exit(&win_user_cpuid_seen,"WIN.USER_CPUID retired_rip=",rip);
#endif
 return true;
}
static bool firmware_exception_exit(const struct firmware_exit_frame *f){
 (void)f;
 firmware_vm.bsp.debug_read.failed=true;
 log_text("OVMF.IRQ exception_exit_no_debug_state_resume\n");
 return false;
}
static bool firmware_dr_exit(const struct firmware_exit_frame *f){
 return f->len<=15&&disk_debug(f->rip,f->q,(unsigned)f->len,f->flags,f->blocking,f->pending_debug,(uint32_t)f->vector);
}
static bool firmware_invlpg_exit(const struct firmware_exit_frame *f){
 if(!firmware_instruction_admit(14,f))return false;
#ifdef SYLE_FIRMWARE_DISK
 return disk_invlpg(f->rip,f->q,(unsigned)f->len);
#else
 return false;
#endif
}
static bool firmware_rdtsc_exit(const struct firmware_exit_frame *f){
 return firmware_instruction_admit(16,f)&&firmware_tsc_exit(16,f);
}
static bool firmware_vmx_exit(const struct firmware_exit_frame *f){
 if(!firmware_instruction_admit(f->reason,f))return false;
#if defined(SYLE_FIRMWARE_DISK) && defined(SYLE_NESTED_VMX)
 return firmware_vm.nested_enabled&&firmware_vm.nested_ops.handle_insn&&
        firmware_vm.nested_ops.handle_insn(firmware_vm.nested_ops.ctx,0,(uint32_t)f->reason,f->rip,(uint32_t)f->len,f->q,f->flags)==SYLE_NESTED_CONTINUE;
#else
 return false;
#endif
}
static bool firmware_xsetbv_exit(const struct firmware_exit_frame *f){
 if(!firmware_instruction_admit(55,f))return false;
#if defined(SYLE_FIRMWARE_DISK) && defined(SYLE_WINDOWS_GUEST)
 const uint64_t rip=f->rip,len=f->len,flags=f->flags;
  if(len!=3||!(firmware_vm.bsp.mode.cr4&FCM_OSXSAVE))return false;
  uint64_t value=((uint64_t)(uint32_t)firmware_vm.bsp.native.gpr[3]<<32)|(uint32_t)firmware_vm.bsp.native.gpr[0];
  if(!fcm_xcr0_write(&firmware_vm.bsp.native.guest_xcr0,firmware_vm.bsp.native.gpr[2],value))return firmware_inject_gp(&firmware_vm.bsp,flags);
  return wr(0x681e,rip+len);

#else
 return false;
#endif
}
static bool firmware_rdpmc_exit(const struct firmware_exit_frame *f){
 if(!firmware_instruction_admit(15,f))return false;
#if defined(SYLE_FIRMWARE_DISK) && defined(SYLE_WINDOWS_GUEST)
 const uint64_t rip=f->rip,len=f->len,flags=f->flags,cs=f->cs;
  enum gpm_instruction_result result=gpm_retire_rdpmc(&firmware_vm.bsp.native.pmu,firmware_vm.bsp.native.pmu_available,
   firmware_vm.bsp.native.gpr,cs&3,firmware_vm.bsp.mode.cr4,rip,len,flags,false,0,pic_write);
  if(result==GPM_INSTRUCTION_GP)return firmware_inject_gp(&firmware_vm.bsp,flags);
  return result==GPM_INSTRUCTION_COMMITTED;

#else
 return false;
#endif
}
static bool firmware_wbinvd_exit(const struct firmware_exit_frame *f){
 if(!firmware_instruction_admit(54,f))return false;
 const uint64_t reason=54,rip=f->rip,len=f->len,q=f->q,cs=f->cs,flags=f->flags;
#ifdef SYLE_WINDOWS_GUEST
  /* A hardware WBINVD exit identifies the instruction even during the
   * firmware's CR0.CD transition, when the normal page walker is offline. */
  if(q||len!=2||(cs&3)||rip>UINT64_MAX-len)return false;
  struct cache_retirement_context c={.state=&firmware_vm.bsp.cache,.next=rip+len};
  if(!vmx_capture_quiet_retirement(&c.retirement,0,cache_read))return false;
  return fwb_effect(c.state,true,&c,guest_cache_barrier,cache_retire_rip);
#endif
  uint64_t secondary,cr0,cr3,cr4,efer;
  if(!rd(0x401e,&secondary)||!rd(0x6800,&cr0)||!rd(0x6802,&cr3)||
   !rd(0x6804,&cr4)||!rd(0x2806,&efer))return false;
  log_text("OVMF.CLOCK_APIC cache_exit reason54 q=");log_hex(q);log_text(" len=");log_hex(len);
  log_text(" secondary=");log_hex(secondary);log_text(" cr0=");log_hex(cr0);log_text(" cr3=");log_hex(cr3);
  log_text(" cr4=");log_hex(cr4);log_text(" efer=");log_hex(efer);log_text(" flags=");log_hex(flags);log_text("\n");
  io_instruction_diag(rip);
  struct vmx_retirement retirement;
  uint8_t bytes[15];size_t available=io_instruction_fetch(rip,bytes);
  if(!vmx_capture_quiet_retirement(&retirement,0,cache_read)||
   !(secondary&(UINT64_C(1)<<6))||!(host_pool.bsp.host.caps.secondary&(UINT64_C(1)<<38))||!fwb_cache_allowed())return false;
  if(firmware_vm.bsp.cache_attempted)return false;
  log_text("OVMF.CACHE_KVM exported_secondary_caps=");log_hex(host_pool.bsp.host.caps.secondary);log_text("\n");
  bool result=fwb_apply_retire(&firmware_vm.bsp.cache,(uint32_t)reason,q,rip,(unsigned)len,
   (unsigned)(cs&3),bytes,available,&retirement,true,true,&firmware_vm.bsp.cache_attempted,cache_sample,cache_maintain,pic_write);
  log_text("OVMF.CACHE_KVM transaction_result=");log_hex(result);
  log_text(" attempted=");log_hex(firmware_vm.bsp.cache_attempted);log_text(" terminal=");log_hex(firmware_vm.bsp.cache.failed);log_text("\n");
  return result;

}
#ifdef SYLE_FIRMWARE_PERSISTENT
static void firmware_service_external_irq(void){
 __asm__ volatile("sti; nop; cli":::"memory");
 pci_pt_deliver_pending();
}
#endif
/* These exits have no instruction to retire. Entry receipts are settled before dispatch. */
static bool firmware_async_identity(void *ctx,const struct vm_exit_info *info,uint32_t reason){
 return ctx==&firmware_vm&&info&&!info->cpu_id&&info->reason==reason;
}
static enum vm_exit_action firmware_irq_window_cb(void *ctx,const struct vm_exit_info *info){
 if(!firmware_async_identity(ctx,info,7))return VM_EXIT_FAULT;
#ifdef SYLE_FIRMWARE_DISK
 if(firmware_vm.bsp.legacy_pic.active){
  if(!firmware_vm.bsp.legacy_pic.window||!gw_window_exit(0,disk_read_field,irq_write,
      firmware_vm.bsp.legacy_pic.runtime.must_one,firmware_vm.bsp.legacy_pic.runtime.allowed_one))return VM_EXIT_FAULT;
  firmware_vm.bsp.legacy_pic.window=false;
  return VM_EXIT_CONTINUE;
 }
#endif
 if(!firmware_vm.bsp.irq_window_rechecked)return VM_EXIT_FAULT;
 firmware_vm.bsp.irq_window_rechecked=false;
 return VM_EXIT_CONTINUE;
}
static enum vm_exit_action firmware_external_irq_cb(void *ctx,const struct vm_exit_info *info){
 if(!firmware_async_identity(ctx,info,1))return VM_EXIT_FAULT;
#ifdef SYLE_FIRMWARE_PERSISTENT
 if(pci_pt_active()){
  firmware_service_external_irq();
  return VM_EXIT_CONTINUE;
 }
#endif
 return VM_EXIT_FAULT;
}
static enum vm_exit_action firmware_tpr_threshold_cb(void *ctx,const struct vm_exit_info *info){
 if(!firmware_async_identity(ctx,info,43))return VM_EXIT_FAULT;
#ifdef SYLE_WINDOWS_GUEST
 if(firmware_vm.bsp.tpr.value&&firmware_vm.bsp.tpr.threshold)return VM_EXIT_CONTINUE;
#endif
 return VM_EXIT_FAULT;
}
static enum vm_exit_action firmware_monitor_trap_cb(void *ctx,const struct vm_exit_info *info){
 if(!firmware_async_identity(ctx,info,37))return VM_EXIT_FAULT;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_TRACE_E1_CR8)
 return VM_EXIT_CONTINUE;
#else
 return VM_EXIT_FAULT;
#endif
}
#ifdef SYLE_GUEST_SMP
#define SYLE_AP_ROUTE(name) firmware_ap_##name##_route
#else
#define SYLE_AP_ROUTE(name) NULL
#endif
static enum vm_exit_action firmware_registered_exit(void *ctx,const struct vm_exit_info *info,
 uint32_t expected,bool (*handler)(const struct firmware_exit_frame*),bool (*ap_handler)(const char **)){
 (void)ap_handler;
 if(ctx!=&firmware_vm||!info||info->reason!=expected)return VM_EXIT_FAULT;
#ifdef SYLE_GUEST_SMP
 if(info->cpu_id)return firmware_ap_dispatch_cb(ctx,info,ap_handler);
#endif
 if(info->cpu_id)return VM_EXIT_FAULT;
 struct firmware_exit_frame frame;bool handled;
 if(!firmware_exit_admit(expected,&frame,&handled))return VM_EXIT_FAULT;
 return handled||handler(&frame)?VM_EXIT_CONTINUE:VM_EXIT_FAULT;
}
static enum vm_exit_action firmware_timer_cb(void *ctx,const struct vm_exit_info *info){
 return firmware_registered_exit(ctx,info,52,firmware_timer_exit,SYLE_AP_ROUTE(timer));
}
static enum vm_exit_action firmware_halt_cb(void *ctx,const struct vm_exit_info *info){
 return firmware_registered_exit(ctx,info,12,firmware_halt_exit,SYLE_AP_ROUTE(halt));
}
static enum vm_exit_action firmware_pause_cb(void *ctx,const struct vm_exit_info *info){
 return firmware_registered_exit(ctx,info,40,firmware_pause_exit,SYLE_AP_ROUTE(pause));
}
static enum vm_exit_action firmware_io_cb(void *ctx,const struct vm_exit_info *info){
 return firmware_registered_exit(ctx,info,30,firmware_io_exit,SYLE_AP_ROUTE(io));
}
static enum vm_exit_action firmware_mmio_cb(void *ctx,const struct vm_exit_info *info){
 return firmware_registered_exit(ctx,info,48,firmware_mmio_exit,SYLE_AP_ROUTE(mmio));
}
static enum vm_exit_action firmware_cpuid_cb(void *ctx,const struct vm_exit_info *info){
 return firmware_registered_exit(ctx,info,10,firmware_cpuid_exit,SYLE_AP_ROUTE(cpuid));
}
static enum vm_exit_action firmware_cr_cb(void *ctx,const struct vm_exit_info *info){
 return firmware_registered_exit(ctx,info,28,firmware_cr_exit,SYLE_AP_ROUTE(cr));
}
static enum vm_exit_action firmware_rdmsr_cb(void *ctx,const struct vm_exit_info *info){
 return firmware_registered_exit(ctx,info,31,firmware_rdmsr_exit,SYLE_AP_ROUTE(msr));
}
static enum vm_exit_action firmware_wrmsr_cb(void *ctx,const struct vm_exit_info *info){
 return firmware_registered_exit(ctx,info,32,firmware_wrmsr_exit,SYLE_AP_ROUTE(msr));
}
static enum vm_exit_action firmware_exception_cb(void *ctx,const struct vm_exit_info *info){
 return firmware_registered_exit(ctx,info,0,firmware_exception_exit,SYLE_AP_ROUTE(exception));
}
static enum vm_exit_action firmware_dr_cb(void *ctx,const struct vm_exit_info *info){
 return firmware_registered_exit(ctx,info,29,firmware_dr_exit,SYLE_AP_ROUTE(dr));
}
static enum vm_exit_action firmware_invlpg_cb(void *ctx,const struct vm_exit_info *info){
 return firmware_registered_exit(ctx,info,14,firmware_invlpg_exit,SYLE_AP_ROUTE(invlpg));
}
static enum vm_exit_action firmware_rdtsc_cb(void *ctx,const struct vm_exit_info *info){
 return firmware_registered_exit(ctx,info,16,firmware_rdtsc_exit,SYLE_AP_ROUTE(rdtsc));
}
static enum vm_exit_action firmware_rdpmc_cb(void *ctx,const struct vm_exit_info *info){
 return firmware_registered_exit(ctx,info,15,firmware_rdpmc_exit,SYLE_AP_ROUTE(rdpmc));
}
static enum vm_exit_action firmware_xsetbv_cb(void *ctx,const struct vm_exit_info *info){
 return firmware_registered_exit(ctx,info,55,firmware_xsetbv_exit,SYLE_AP_ROUTE(xsetbv));
}
static enum vm_exit_action firmware_wbinvd_cb(void *ctx,const struct vm_exit_info *info){
 return firmware_registered_exit(ctx,info,54,firmware_wbinvd_exit,SYLE_AP_ROUTE(wbinvd));
}
static enum vm_exit_action firmware_vmx_cb(void *ctx,const struct vm_exit_info *info){
 if(!info||!((info->reason>=19&&info->reason<=27)||info->reason==50||info->reason==53))return VM_EXIT_FAULT;
 return firmware_registered_exit(ctx,info,info->reason,firmware_vmx_exit,SYLE_AP_ROUTE(vmx));
}
#undef SYLE_AP_ROUTE
static bool fmg_bind_dispatch(struct firmware_vm *vm){
 const struct vm_exit_handlers handlers={.ctx=vm,.on_preemption_timer=firmware_timer_cb,
  .on_hlt=firmware_halt_cb,.on_pause=firmware_pause_cb,.on_io=firmware_io_cb,
  .on_mmio=firmware_mmio_cb,.on_cpuid=firmware_cpuid_cb,.on_cr_access=firmware_cr_cb,
  .on_rdmsr=firmware_rdmsr_cb,.on_wrmsr=firmware_wrmsr_cb,
  .on_exception=firmware_exception_cb,.on_dr_access=firmware_dr_cb,.on_invlpg=firmware_invlpg_cb,
  .on_rdtsc=firmware_rdtsc_cb,.on_rdpmc=firmware_rdpmc_cb,.on_xsetbv=firmware_xsetbv_cb,
  .on_wbinvd=firmware_wbinvd_cb,.on_vmx_instruction=firmware_vmx_cb,
  .on_irq_window=firmware_irq_window_cb,.on_external_irq=firmware_external_irq_cb,
  .on_tpr_threshold=firmware_tpr_threshold_cb,.on_monitor_trap=firmware_monitor_trap_cb};
 return vm->vm_handle.owner&&syle_vm_ctx_bind_exits(vm->vm_handle,&handlers);
}
static bool dispatch(uint64_t reason){
#ifdef SYLE_WINDOWS_GUEST
 uint64_t start=win_profile_start(reason);
#endif
 struct vm_exit_info exit_info=firmware_vm.bsp.exit;
 if(!(exit_info.valid&CPU_EXIT_BASIC)||exit_info.cpu_id||exit_info.reason!=reason)return false;
 exit_info.owner_cpu=0;
 bool ok=syle_vm_ctx_dispatch_exit(firmware_vm.vm_handle,&exit_info)==VM_EXIT_CONTINUE;
#ifdef SYLE_FIRMWARE_PERSISTENT
 if(!ok&&reason==48){
  struct fmm_memory m={.memory=&firmware_vm.memory};struct fat_exit e={.reason=48};
  uint64_t ar=0,selector=0,event=0,vector=0;
  rd(0x681e,&e.rip);rd(0x6400,&e.qualification);rd(0x640a,&e.linear);rd(0x2400,&e.physical);
  rd(0x6800,&m.cr0);rd(0x6802,&m.cr3);rd(0x6804,&m.cr4);rd(0x2806,&m.efer);
  rd(0x4816,&ar);rd(0x0802,&selector);m.cs_ar=ar;m.cs_selector=selector;
  rd(0x681a,&e.dr7);rd(0x4016,&event);e.entry_event=event;
  rd(0x4408,&vector);e.vectoring=vector;rd(0x4824,&e.blocking);rd(0x6822,&e.pending_debug);
  rd(0x680c,&e.ds_base);rd(0x6806,&e.es_base);rd(0x680a,&e.ss_base);
  pci_pt_mmio_failed(0,&m,&e);
  log_text("PCI_PT.MMIO_REGS rbx=");log_hex(firmware_vm.bsp.native.gpr[1]);
  log_text(" cr0=");log_hex(m.cr0);log_text(" cr4=");log_hex(m.cr4);
  log_text(" efer=");log_hex(m.efer);log_text(" claimed=");log_hex(pci_pt_address(e.physical,false));log_text("\n");
 }
#endif
#ifdef SYLE_WINDOWS_GUEST
 win_profile_end(reason,start);
#endif
 return ok;
}
static uint64_t fmg_observed,fmg_reason;
static bool fmg_io_failed;
static int fmg_failed_step(struct firmware_vm *,unsigned);
#ifdef SYLE_GUEST_SMP
static bool prepare_parked_ap(struct firmware_vm *vm){
 if((vm->aps[vm->selected_ap-1]).page||!lvs_init(&(vm->aps[vm->selected_ap-1]).execution.state)||
    !syle_vm_bind_cpu(vm->selected_ap,&vm->aps[vm->selected_ap-1].execution.state)||
    !firmware_vcpu_bind_state(&vm->aps[vm->selected_ap-1].execution)||
    !bind_vcpu_architecture(&vm->aps[vm->selected_ap-1].execution,&vm->aps[vm->selected_ap-1].page))return false;
#ifdef SYLE_HOST_PARALLEL
 unsigned owner=fmp_owner(vm->selected_ap);
 if(!owner&&!lvn_bind(&(vm->aps[vm->selected_ap-1]).execution.native,&(vm->aps[vm->selected_ap-1]).execution.state_ops))return false;
#else
 if(!lvn_bind(&(vm->aps[vm->selected_ap-1]).execution.native,&(vm->aps[vm->selected_ap-1]).execution.state_ops))return false;
#endif
 uint64_t page=alloc(0);
 if(!page)return false;
 if(page==host_pool.bsp.host.cpu.page||page==host_pool.bsp.host.vmcs.page||fwm_owned_page(&vm->memory,page))fatal();
 uint32_t *region=map(0,page);
 unsigned bits=(host_pool.bsp.host.basic&(1ull<<48))?32:host_pool.bsp.host.caps.physical_bits;
 if(!region||(page&4095)||(page>>bits)||!wb(0,page)){
  if(!release(0,page))fatal();
  return false;
 }
 for(unsigned i=0;i<1024;i++)region[i]=0;
 region[0]=host_pool.bsp.host.basic&0x7fffffff;
 (vm->aps[vm->selected_ap-1]).page=page;
#ifdef SYLE_HOST_PARALLEL
 if(owner){
  if(!fmp_call(owner,FMP_BIND_VCPU,vm->selected_ap,page))return false;
 }else
#endif
 if(!host_pool.bsp.ops.vmclear(host_pool.bsp.ops.context,page))fatal();
 (vm->aps[vm->selected_ap-1]).execution.mode.cr0=0x60000010;
 guest_apic_init_mode(&(vm->aps[vm->selected_ap-1]).execution.lapic,0,false);
 if(!ft100_mmio_init(&(vm->aps[vm->selected_ap-1]).timer,firmware_vm.bsp.firmware_apic.epoch,firmware_vm.bsp.firmware_apic.reference,clock_source.max_gap))return false;
#ifdef SYLE_HOST_PARALLEL
 if(owner){
  for(unsigned i=0;i<15;i++)(vm->aps[vm->selected_ap-1]).execution.native.gpr[i]=host_pool.bsp.host.plan.gpr[i];
  return true;
 }
#endif
 if(!lvb_switch_current(&host_pool.bsp.backend,host_pool.bsp.host.vmcs.page,page))return false;
 bool ok=fwh_program_reset(&host_pool.bsp.host,(uintptr_t)(fallback_stack+sizeof fallback_stack),(uintptr_t)fallback);
 for(unsigned i=0;i<15;i++)(vm->aps[vm->selected_ap-1]).execution.native.gpr[i]=host_pool.bsp.host.plan.gpr[i];
 if(!lvb_switch_current(&host_pool.bsp.backend,page,host_pool.bsp.host.vmcs.page))fatal();
 return ok;
}
#endif
static bool fmg_uefi_configure_machine(struct firmware_vm *vm);
#if defined(SYLE_FIRMWARE_DISK) && defined(SYLE_FIRMWARE_PERSISTENT)
static bool fmg_select_storage(struct firmware_vm *vm){
 if(!pci_pt_has_nvme())return true;
 if(!syle_uefi_machine_select_storage(SYLE_STORAGE_PASSTHROUGH_NVME))return false;
 /* Hide only the guest transport. The host store still owns its boot controller
  * and must remain available for flush/reap and retained warm restart. */
 vfr_abort(&vm->devices.disk_ram);
 if(vm->devices.disk){vm->devices.disk->bar=0;vm->devices.disk->command=0;}
 vm->devices.state->disk_attached=false;
 log_text("[5/6] STORAGE: Default PCIe NVMe passthrough active (legacy virtio_blk detached)\n");
 return true;
}
#endif
static bool fmg_prepare_runtime(struct firmware_vm *vm){
#ifdef SYLE_NESTED_VMX
 for(unsigned i=0;vm->nested_enabled&&i<FW_CPU_COUNT;i++){
  struct nested_l1_context *ctx=&vm->nested[i];
  *ctx=(struct nested_l1_context){.vmcs={.vmcs_region=NVMX_NONE,.current=NVMX_NONE,.physical_bits=FBOOT_PHYSICAL_BITS},
   .last_field=NVMX_NONE,.l1_mode=&vm->bsp.mode,.l1_native=&vm->bsp.native,.l1_state=&vm->bsp.state,.l1_ops=&vm->bsp.state_ops,
   .l1_page=&host_pool.bsp.host.vmcs.page,.debug=&firmware_vm.bsp.debug};
#ifdef SYLE_GUEST_SMP
  if(i){
   struct firmware_ap_cpu *ap=&vm->aps[i-1];
   ctx->l1_mode=&ap->execution.mode;ctx->l1_native=&ap->execution.native;
   ctx->l1_state=&ap->execution.state;ctx->l1_ops=&ap->execution.state_ops;ctx->l1_page=&ap->page;ctx->debug=&ap->execution.debug;
  }
#endif
 }
 vm->nested_current=vm->nested;
 if(vm->nested_enabled&&!nested_firmware_bind_ops(&vm->nested_engine,&vm->nested_ops))return false;
#endif
 if(!foc_init(&observation_trace,observation_bytes,sizeof observation_bytes,0,observation_sink))return false;
 log_text("OVMF.CACHE_KVM nondefault_single_maintenance_fixture\n");
 log_text("OVMF.CLOCK_APIC begin NONDEFAULT timer32 IRQ experiment; host-tested ownership, native delivery unverified\n");
 if(!lvn_bind(&vm->bsp.native,&vm->bsp.state_ops)){log_text("OVMF.CLOCK_APIC fail=native_bind\n");return false;}
 if(!lvs_init(&vm->bsp.state)){log_text("OVMF.CLOCK_APIC fail=state_init\n");return false;}
 if(!syle_vm_bind_cpu(0,&vm->bsp.state)||!firmware_vcpu_bind_state(&vm->bsp)||
    !bind_vcpu_architecture(&vm->bsp,&host_pool.bsp.host.vmcs.page))return false;
 if(!host_pool.resources.resources_ready||!lvb_is_owner(&host_pool.bsp.backend)||!safe())return false;
 if(!cpu_init()){log_text("OVMF.CLOCK_APIC fail=cpu_profile_host\n");return false;}
 /* Preparing guest RAM can exceed the maximum gap between clock samples.
  * Start device clocks after allocation, before exposing them to the guest. */
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(win_warm_restart){
  if(!fwm_cpp_warm_reset(&vm->memory,firmware_probe_start,firmware_probe_end-firmware_probe_start))return false;
 }else
#endif
 if(!prepare_firmware_memory(vm,host_pool.bsp.ops.physical_bits)){log_text("OVMF.CLOCK_APIC fail=memory_prepare\n");if(!fwm_cpp_release(&vm->memory))fatal();return false;}
 /* Every following device/VMCS adapter may retain the original C bank. Mark
  * that obligation before exposing any borrower, including DMA setup. */
 if(!fwm_cpp_publish(&vm->memory))return false;
 perf_early_mark("ram_ready");
 lpic_init(&vm->devices.state->pic);
 if(!fag_init(&vm->bsp.firmware_apic.device)||!clock_init(vm)){log_text("OVMF.CLOCK_APIC source_admission_failed\n");return false;}
 /* This target has no PIC/PIT/UART IRQ producer, LINT signal source or
  * router. Enabling this contract is NOT an interrupt-delivery feature. */
 if(!flq_pic_quiet(&vm->devices.state->pic)||!fag_lint0_quiet_enable(&firmware_vm.bsp.firmware_apic.device)||
 !fag_lint1_quiet_enable(&firmware_vm.bsp.firmware_apic.device))return false;
 const struct fpp_features pm_features={.pm={.sci_control=true,
#ifdef SYLE_WINDOWS_GUEST
 .timer_irq=true,.s5=true,.s5_type=0
#endif
 },
#ifdef SYLE_WINDOWS_GUEST
 .absent_dword_port=0x5658
#endif
 };
 if(!fpp_init_features(&vm->devices.state->pci,vm->bsp.firmware_apic.epoch,vm->bsp.firmware_apic.reference,clock_source.max_gap,&pm_features))return false;
 log_text("[3/6] CLOCK: Host clock ready\n");
 log_text("[4/6] RAM: Allocating guest memory...\n");
 log_text("OVMF.CLOCK_APIC bindings ready\n");
#ifdef SYLE_FIRMWARE_DISK
 struct vro_io disk_io;
 log_text("[5/6] DISK: Probing ATA / USB xHCI storage...\n");
 vm->devices.state->disk_attached=true;
 if(!disk_legacy_init(vm)||!disk_bytes||!vfr_bind(&vm->devices.disk_ram,&vm->memory,&disk_io)||!disk_transport_init(vm,disk_io,disk_bytes,disk_size)){log_text("[ERROR] DISK backend init failed\n");return false;}
 perf_mark("storage_ready");
 log_text("[5/6] DISK: Storage bound\n");
#ifdef SYLE_FIRMWARE_PERSISTENT
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(!win_warm_restart){
#endif
 if(pci_pt_init(krnl_boot_acpi_rsdp(),&vm->memory,host_pool.bsp.backend.apic_id))
  log_text("[5/6] VTD: PCIe passthrough enabled for devices listed above\n");
 else if(pci_pt_active())return false;
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 }
#endif
 if(!fmg_select_storage(vm))return false;
#endif
#endif
 perf_mark("passthrough_setup_done");
 if(!fvr_init(&firmware_vm.rom.vars,&vm->memory)){log_text("OVMF.CACHE_KVM fail=vars_ROM_contract\n");return false;}
 log_text("OVMF.CACHE_KVM vars_ROM_candidate=");log_hex(firmware_vm.rom.vars.address);log_text(" original=");log_hex(firmware_vm.rom.vars.original);log_text("\n");
#ifdef SYLE_FIRMWARE_CODE_ROM
 if(!fcode_init(&firmware_vm.rom.code,&vm->memory)){log_text("OVMF.CODE_ROM fail=contract\n");return false;}
 log_text("OVMF.CODE_ROM candidate=");log_hex(firmware_vm.rom.code.address);
 log_text(" original=");log_hex(firmware_vm.rom.code.original);log_text("\n");
#endif
 if(!fcr_init(&vm->devices.state->rtc,&vm->memory.layout,firmware_vm.bsp.firmware_apic.epoch,firmware_vm.bsp.firmware_apic.reference)){log_text("OVMF.CLOCK_APIC fail=cmos_memory_layout\n");return false;}
 if(!fwh_rebind_vmcs(&host_pool.bsp.host,&vm->memory,(uint64_t)(uintptr_t)(fallback_stack+sizeof fallback_stack),(uint64_t)(uintptr_t)fallback)){
  log_text("FWH.OPEN_FAIL cr0=");log_hex(host_pool.bsp.host.host.cr0);
  log_text(" cr4=");log_hex(host_pool.bsp.host.host.cr4);
  log_text(" efer=");log_hex(host_pool.bsp.host.host.efer);
  log_text(" dr7=");log_hex(host_pool.bsp.host.host.dr7);
  log_text(" dbg=");log_hex(host_pool.bsp.host.host.debugctl);
  return false;
 }
#ifdef SYLE_HOST_PARALLEL
 if(!fmp_open_lanes())return false;
#endif
#ifdef SYLE_GUEST_SMP
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  vm->selected_ap=id;
  bool ok=prepare_parked_ap(vm);
  vm->selected_ap=1;
  if(!ok)return false;
 }
#ifdef SYLE_WINDOWS_GUEST
 /* The guest can schedule a thread on any vCPU after querying CPUID. */
 for(unsigned id=1;id<FW_CPU_COUNT;id++)
 {
  vm->bsp.native.pmu_available &= vm->aps[id-1].execution.native.pmu_available;
  vm->bsp.native.extra_cr4 &= vm->aps[id-1].execution.native.extra_cr4;
 }
 for(unsigned id=1;id<FW_CPU_COUNT;id++)
 {
  vm->aps[id-1].execution.native.pmu_available=vm->bsp.native.pmu_available;
  vm->aps[id-1].execution.native.extra_cr4=vm->bsp.native.extra_cr4;
 }
#endif
#endif
#ifdef SYLE_WINDOWS_GUEST
 log_text("WIN.CPU extra_cr4=");log_hex(vm->bsp.native.extra_cr4);log_text("\n");
#endif
 if(!syle_uefi_machine_assemble_platform(&vm->devices.state->firmware_config.stream,
                                         vm->memory.layout.ram.size,ffc_init_profile))return false;
#ifdef SYLE_FIRMWARE_HALT
 uint64_t halt_misc;
 if(!host_pool.bsp.ops.read_msr(host_pool.bsp.ops.context,0x485,&halt_misc))return false;
 halt_supported=(halt_misc&0x40)!=0;
 log_text("OVMF.HLT capability misc=");log_hex(halt_misc);log_text(" supported=");log_hex(halt_supported);log_text("\n");
 if(!halt_supported)return false;
#endif
 uint64_t pin_controls;if(!rd(0x4000,&pin_controls)||!fag_host_events_exit(pin_controls))return false;
 log_text("OVMF.CLOCK_APIC host_external_nmi_exiting pin=");log_hex(pin_controls);log_text("\n");
 if(!FW_SHARED_INVEPT()||host_pool.bsp.host.caps.timer_shift>24)return false;
 for(unsigned i=0;i<15;i++)vm->bsp.native.gpr[i]=host_pool.bsp.host.plan.gpr[i];
 vm->bsp.mode=(struct cpu_control_state){.cr0=0x60000010};
 if(!fdr_init(&firmware_vm.bsp.debug_read,host_pool.bsp.host.vmcs.page,host_pool.bsp.host.vmcs.page)||
    !ftsc_init(&vm->tsc,host_pool.bsp.host.vmcs.page,vm->bsp.firmware_apic.epoch,vm->bsp.firmware_apic.clock.timer.origin,clock_source.max_gap,clock_source.properties.cpu))return false;
#ifdef SYLE_WINDOWS_GUEST
 firmware_vm.tsc.adjustable=true;
#endif
 log_text("OVMF.TSC virtual_hz=10MHz boot_origin=");log_hex(firmware_vm.tsc.origin);log_text(" epoch=");log_hex(firmware_vm.tsc.epoch);log_text(" cpu=");log_hex(firmware_vm.tsc.cpu);log_text("\n");
 perf_mark("vm_ready");
 fmg_observed=0;
 log_text("M2 continuous runtime, 64 entries per management call\n");
 return true;
}
static bool fmg_begin_run(void *context){
 if(context!=&firmware_vm)return false;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
 if(++win_slice==0){fmg_failed_step(context,__LINE__);return false;}
#endif
 return true;
}
static enum vm_round_outcome fmg_round_failure(struct firmware_vm *vm,unsigned line){
 fmg_failed_step(vm,line);return VM_ROUND_FAILED;
}
static enum vm_round_outcome fmg_service_cycle(void *context,uint64_t remaining,uint64_t *consumed){
 struct firmware_vm *vm=context;
 (void)remaining;
 vm->smp.cycle_exit_pending=false;
 *consumed=1;

#ifdef SYLE_BOOT_PERF
  if(!persistent_service(vm))return fmg_round_failure(vm,__LINE__);
#endif
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
  if(vm->platform_control.reboot||vm->devices.state->pci.pm.poweroff)return vm->platform_control.reboot?VM_ROUND_RESET:VM_ROUND_POWER_OFF;
#endif
 return VM_ROUND_CONTINUE;
}
static enum vm_round_outcome fmg_schedule_peers(void *context,uint64_t remaining,uint64_t *consumed){
 struct firmware_vm *vm=context;
 (void)vm;(void)remaining;(void)consumed;
#ifdef SYLE_GUEST_SMP
#ifdef SYLE_RUNTIME_PARALLEL
  const bool parallel_l1=vm->smp.handoff&&firmware_vm.bsp.legacy_pic.active;
  bool schedule_peers=true;
#ifdef SYLE_NESTED_VMX
  /* During nested entry/exit, KVM services a single guest interrupt
   * across multiple L1 exits. Bound the number of full AP rounds on
   * that path, while preserving unconditional service on BSP idle. */
  if(vm->nested_enabled&&FW_CPU_COUNT>4&&vm->nested[0].cpu.launched){
   unsigned interval=1;
   if(!vm->nested[1].cpu.launched)interval=8;
   if(FMP_HOST_CPUS>4){
    /* A full remote round dispatches exits serially on the BSP. Bound
     * that work per BSP entry, including the INIT/SIPI send sequence. */
    interval=vm->nested[FW_CPU_COUNT-1].cpu.launched?(FMP_HOST_CPUS+3)/4:8;
   }
   schedule_peers=(vm->smp.nested_bsp_turn++%interval)==0;
  }
#endif
  if(!parallel_l1){
#elif defined(SYLE_HOST_PARALLEL)
  fmp_cpu_mask parallel_aps=0;
#endif
#ifdef SYLE_RUNTIME_SMP
  unsigned ap_runs=0,first=vm->smp.ap_cursor;
  unsigned ap_budget=vm->smp.handoff&&FW_CPU_COUNT>8?8:FW_CPU_COUNT;
  for(unsigned offset=0;offset+1<FW_CPU_COUNT;offset++){
   unsigned id=1+first+offset;
   if(id>=FW_CPU_COUNT)id-=FW_CPU_COUNT-1;
#else
  for(unsigned id=1;id<FW_CPU_COUNT;id++){
#endif
#if defined(SYLE_NESTED_VMX) && NESTED_L1_CPUS > 2
   if(vm->nested_enabled&&vm->nested[id].pause_backoff){
    vm->nested[id].pause_backoff--;
    continue;
   }
#endif
   vm->selected_ap=id;
#ifdef SYLE_WINDOWS_GUEST
#ifdef SYLE_NESTED_VMX
   if(vm->nested_enabled&&vm->nested[id].entry.suspended&&vm->nested[id].entry.halted){
    uint64_t now;uint8_t v;
    win_pmu_interrupt(&(vm->aps[vm->selected_ap-1]).execution.native,&(vm->aps[vm->selected_ap-1]).execution.lapic);
    if(!linux_lapic_poll(id,&now))return fmg_round_failure(vm,__LINE__);
    if(!(vm->aps[vm->selected_ap-1]).execution.lapic.nmi_pending&&
       (!vm->nested[id].entry.halt_if||!guest_apic_select(&(vm->aps[vm->selected_ap-1]).execution.lapic,&v)))continue;
   }
#endif
   if((vm->aps[vm->selected_ap-1]).spin_retry>firmware_vm.bsp.firmware_apic.reference){
    uint8_t vector;
    if(!(vm->aps[vm->selected_ap-1]).execution.lapic.nmi_pending&&!guest_apic_select(&(vm->aps[vm->selected_ap-1]).execution.lapic,&vector))continue;
   }
#endif
#ifdef SYLE_RUNTIME_SMP
   if((vm->aps[vm->selected_ap-1]).pause_until>firmware_vm.bsp.firmware_apic.reference)continue;
#endif
   if(vm->smp.handoff&&!(vm->aps[vm->selected_ap-1]).initialized&&!(vm->aps[vm->selected_ap-1]).runnable&&((vm->aps[vm->selected_ap-1]).halt_if||(vm->aps[vm->selected_ap-1]).execution.lapic.nmi_pending)){
    uint64_t now;uint8_t v;
    if(!linux_lapic_poll(id,&now))return fmg_round_failure(vm,__LINE__);
    (vm->aps[vm->selected_ap-1]).runnable=(vm->aps[vm->selected_ap-1]).execution.lapic.nmi_pending||guest_apic_select(&(vm->aps[vm->selected_ap-1]).execution.lapic,&v);
   }
#if defined(SYLE_HOST_PARALLEL) && !defined(SYLE_RUNTIME_PARALLEL)
   if(id<host_pool.count&&(vm->aps[vm->selected_ap-1]).runnable&&vm->smp.handoff&&firmware_vm.bsp.legacy_pic.active
#ifdef SYLE_NESTED_VMX
      &&(!vm->nested_enabled||(!vm->nested[0].entry.suspended&&!vm->nested[id].entry.suspended))
#endif
     ){
    parallel_aps|=fmp_cpu_bit(id);
    continue;
   }
#endif
   if(!(vm->aps[vm->selected_ap-1]).runnable)continue;
   if(!firmware_ap_step())return fmg_round_failure(vm,__LINE__);
#ifdef SYLE_RUNTIME_SMP
   /* Rotate busy APs between BSP slots so a broadcast cannot make the
    * BSP wait for an entire oversubscribed round of VM entries. */
   if(++ap_runs==ap_budget){
    vm->smp.ap_cursor=id==FW_CPU_COUNT-1?0:id;
    break;
   }
#endif
  }
  vm->selected_ap=1;
#ifdef SYLE_RUNTIME_PARALLEL
  }
#endif
#endif
#ifdef SYLE_RUNTIME_PARALLEL
 vm->smp.cycle_parallel_l1=parallel_l1;
 vm->smp.cycle_schedule_peers=schedule_peers;
#elif defined(SYLE_HOST_PARALLEL)
 vm->smp.cycle_parallel_aps=parallel_aps;
#endif
 return VM_ROUND_CONTINUE;
}
#ifdef SYLE_NESTED_VMX
struct fmg_nested_burst {
 struct firmware_vm *vm;
 enum lvs_result *result;
 uint64_t remaining,*consumed,reason;
};
static bool fmg_nested_burst_eligible(void *context){
 struct fmg_nested_burst *b=context;
 if(*b->consumed>=b->remaining||*b->result!=LVS_EXIT||b->vm->bsp.native.entry_status!=1)return false;
#ifdef SYLE_GUEST_SMP
 return rd(0x4402,&b->reason)&&linux_nested_register_exit(b->reason);
#else
 uint64_t info,flags;
 return rd(0x4402,&b->reason)&&(b->reason==23||b->reason==25)&&
  rd(0x440e,&info)&&(info&(1u<<10))&&rd(0x6820,&flags)&&!(flags&0x200);
#endif
}
static bool fmg_nested_burst_dispatch(void *context){
 return dispatch(((struct fmg_nested_burst *)context)->reason);
}
static bool fmg_nested_burst_enter(void *context){
 struct fmg_nested_burst *b=context;
 struct firmware_vm *vm=b->vm;
 if(!firmware_vcpu_entry_events_valid(&vm->bsp))return false;
 vm->bsp.native.resume=1;vm->bsp.native.entry_status=UINT32_MAX;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
 *b->result=win_run(0,&vm->bsp.state,&vm->bsp.state_ops);
#else
 *b->result=firmware_run_cpu(0,0,&vm->bsp.state,&vm->bsp.state_ops,0,0);
#endif
 if(!safe())fatal();
 /* A non-exit ends the burst; the caller still settles the entry receipt. */
 return true;
}
#endif
struct fmg_primary_entry {
 struct firmware_vm *vm;
 uint64_t remaining,*consumed,irq_attempt,window_attempt,halt_entry_event;
 unsigned lapic_vector;
 bool pic_connected,staged,windowed,halt_receipt,entered_halted;
 bool parallel_l1,schedule_peers,run_ap_after_receipt;
#if defined(SYLE_HOST_PARALLEL) && !defined(SYLE_RUNTIME_PARALLEL)
 fmp_cpu_mask parallel_aps;
#endif
 enum lvs_result result;
};
static bool fmg_primary_failure(struct firmware_vm *vm,unsigned line){
 (void)fmg_round_failure(vm,line);return false;
}
static bool fmg_execute_primary(void *context){
 struct fmg_primary_entry *entry=context;
 struct firmware_vm *vm=entry->vm;
 uint64_t remaining=entry->remaining,*consumed=entry->consumed;
 const bool staged=entry->staged,windowed=entry->windowed,entered_halted=entry->entered_halted;
 const unsigned lapic_vector=entry->lapic_vector;
 (void)remaining;(void)consumed;(void)staged;(void)windowed;(void)entered_halted;(void)lapic_vector;
#ifdef SYLE_RUNTIME_PARALLEL
 const bool parallel_l1=entry->parallel_l1,schedule_peers=entry->schedule_peers;
#elif defined(SYLE_HOST_PARALLEL)
 const fmp_cpu_mask parallel_aps=entry->parallel_aps;
#endif
  /* Only an explicit run receipt authorizes exit accounting. A group that
   * cannot report this BSP's outcome must retain the failure default. */
  enum lvs_result result=LVS_BAD_STATE;
#ifdef SYLE_RUNTIME_PARALLEL
  const bool run_ap_after_receipt=parallel_l1&&(staged||windowed||lapic_vector||firmware_vm.bsp.legacy_pic.window||
                                               firmware_exception_pending(vm)||entered_halted);
  if(parallel_l1&&schedule_peers&&!run_ap_after_receipt){
   if(!fmp_runtime_group(&result))return fmg_primary_failure(vm,__LINE__);
  }else
#elif defined(SYLE_HOST_PARALLEL)
  /* A staged BSP receipt must commit before an AP exit can enqueue a
   * higher-priority IPI or touch the same device. */
  const bool run_ap_after_receipt=parallel_aps&&(
#ifdef SYLE_TRACE_E1_CR8
      e1_trace.active||
#endif
      staged||windowed||lapic_vector||
      firmware_vm.bsp.legacy_pic.window||firmware_exception_pending(vm)||entered_halted);
  if(parallel_aps&&!run_ap_after_receipt){
   if(!firmware_ap_group(parallel_aps,&result))return fmg_primary_failure(vm,__LINE__);
  }else
#endif
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
  result=win_run(0,&vm->bsp.state,&vm->bsp.state_ops);
#else
  result=firmware_run_cpu(0,0,&vm->bsp.state,&vm->bsp.state_ops,0,0);
#endif
#ifdef SYLE_HOST_PARALLEL
  entry->run_ap_after_receipt=run_ap_after_receipt;
#endif
  if(!safe())fatal();
#ifdef SYLE_NESTED_VMX
  /* A register-only VMCS12 access with L1 interrupts disabled cannot
   * consume a PIC event. Share an empty PIC reservation across a bounded
   * burst. Every entry still saves/restores host state. Return the first
   * other exit, including interrupt-window and preemption, to normal dispatch. */
  if(vm->nested_enabled&&vm->nested_current->vmcs.active&&firmware_vm.bsp.legacy_pic.active&&!lapic_vector&&!staged&&!windowed&&
     !firmware_vm.bsp.legacy_pic.window&&!firmware_exception_pending(vm)&&!entered_halted){
   struct fmg_nested_burst burst={vm,&result,remaining,consumed,0};
   const struct vm_burst_ops ops={&burst,fmg_nested_burst_eligible,fmg_nested_burst_dispatch,fmg_nested_burst_enter};
   if(!syle_vm_ctx_burst(vm->vm_handle,&ops,16,&fmg_observed,consumed))return fmg_primary_failure(vm,__LINE__);
  }
#endif
 entry->result=result;
 return true;
}
static bool fmg_settle_primary(void *context){
 struct fmg_primary_entry *entry=context;
 struct firmware_vm *vm=entry->vm;
 const enum lvs_result result=entry->result;
 const uint64_t irq_attempt=entry->irq_attempt,window_attempt=entry->window_attempt;
 const unsigned lapic_vector=entry->lapic_vector;
 const bool pic_connected=entry->pic_connected,windowed=entry->windowed;
 bool staged=entry->staged;
 (void)lapic_vector;(void)pic_connected;
#ifdef SYLE_FIRMWARE_HALT
 bool halt_receipt=entry->halt_receipt;
 const bool entered_halted=entry->entered_halted;
#endif
#if defined(SYLE_BOOT_PERF) && defined(SYLE_FIRMWARE_HALT)
 const uint64_t halt_entry_event=entry->halt_entry_event;
#endif
#ifdef SYLE_HOST_PARALLEL
 const bool run_ap_after_receipt=entry->run_ap_after_receipt;
#ifndef SYLE_RUNTIME_PARALLEL
 const fmp_cpu_mask parallel_aps=entry->parallel_aps;
#endif
#endif
  uint64_t raw_reason=0,raw_vector=0,raw_interrupt=0;bool exit_fields=false;
  if(vm->bsp.native.entry_status==1&&result==LVS_EXIT){
#ifdef SYLE_WINDOWS_GUEST
   if(firmware_vm.bsp.native_paging&&!win_sync_paging(&vm->bsp.mode))return fmg_primary_failure(vm,__LINE__);
#endif
   struct vm_exit_receipt receipt;
   exit_fields=vm_exit_receipt_read(&vm->bsp.exit,0,host_pool.bsp.host.vmcs.page,&receipt);
   if(exit_fields){raw_reason=receipt.reason;raw_vector=receipt.vectoring;raw_interrupt=receipt.interruption;}
  }
#ifdef SYLE_FIRMWARE_DISK
  if(firmware_exception_pending(vm)){
   if(!firmware_exception_after(vm,vm->bsp.native.entry_status==1&&result==LVS_EXIT&&exit_fields&&safe(),(uint32_t)raw_reason,(uint32_t)raw_vector,(uint32_t)raw_interrupt))return fmg_primary_failure(vm,__LINE__);
  }else
#ifdef SYLE_WINDOWS_GUEST
  if(firmware_vm.interrupts.active){
   if(lapic_vector){
    if(!vcpu_event_commit(&vm->bsp.event_commit,&vm->bsp.lapic,
       lapic_vector,exit_fields&&!vm->bsp.state.host_dirty,raw_reason,raw_vector,0,pic_write))return fmg_primary_failure(vm,__LINE__);
    perf_irq_event("accepted",lapic_vector,0,0);
    firmware_vm.interrupts.accepted++;
    staged=halt_receipt=true;
   }
   win_tpr_readback("shadow_readback");
  }else
#endif
  if(firmware_vm.bsp.legacy_pic.active){
#ifdef SYLE_GUEST_SMP
   if(lapic_vector){
    if(!exit_fields||result!=LVS_EXIT||!linux_lapic_after(0,lapic_vector,raw_reason,raw_vector,exit_fields&&!vm->bsp.state.host_dirty))return fmg_primary_failure(vm,__LINE__);
    staged=halt_receipt=true;
   }else
#endif
   if(pic_connected&&!disk_pic_after(vm,vm->bsp.native.entry_status==1&&result==LVS_EXIT&&exit_fields&&safe()&&irq_identity(),(uint32_t)raw_reason,(uint32_t)(raw_vector&0x80000000?raw_vector:0),&halt_receipt)){
    fmg_reason=raw_reason;
    return fmg_primary_failure(vm,__LINE__);
   }
  }else
#endif
  if(staged){
   struct fine_outcome evidence={.evidence={
    .observed={host_pool.bsp.host.vmcs.page,host_pool.bsp.host.vmcs.page,irq_attempt},.staged_info=0x80000020,
    .native_status=vm->bsp.native.entry_status,.reason=(uint32_t)raw_reason,.vectoring=(uint32_t)raw_vector,
    .exit_interruption=(uint32_t)raw_interrupt,.run_reported_exit=result==LVS_EXIT,
    .host_restored=!vm->bsp.state.host_dirty&&safe(),.profile_admitted=irq_identity()},
    .run_result=result,.status_sentinel_set=true,.exit_fields_read=exit_fields};
   enum ftis_result receipt=ftid_after(&firmware_vm.bsp.irq_session,&evidence,0,irq_write);
   log_text("OVMF.IRQ receipt=");log_hex((uint64_t)(int64_t)receipt);
   log_text(" attempt=");log_hex(irq_attempt);log_text(" native_status=");log_hex(vm->bsp.native.entry_status);
   log_text(" reason=");log_hex(raw_reason);log_text(" vectoring=");log_hex(raw_vector);log_text("\n");
   log_text("OVMF.IRQ receipt_owner pending=");log_hex(firmware_vm.bsp.irq_session.owner.pending);
   log_text(" ISR=");log_hex(firmware_vm.bsp.irq_session.owner.in_service);log_text(" reserved=");log_hex(firmware_vm.bsp.irq_session.owner.reserved);
   log_text(" terminal=");log_hex(firmware_vm.bsp.irq_session.owner.terminal);log_text("\n");
   if(receipt!=FTIS_ACCOUNTED)return fmg_primary_failure(vm,__LINE__);
#ifdef SYLE_FIRMWARE_HALT
   halt_receipt=true;
#endif
  }
  if(windowed){
   uint64_t actual_primary;
   if(!exit_fields||!irq_identity()||!rd(0x4002,&actual_primary)||actual_primary>UINT32_MAX||
    fiw_after(&firmware_vm.bsp.irq_window,host_pool.bsp.host.vmcs.page,host_pool.bsp.host.vmcs.page,window_attempt,(uint32_t)actual_primary,
      (uint32_t)raw_reason,true,0,irq_write)!=FIW_RECHECK)return fmg_primary_failure(vm,__LINE__);
   vm->bsp.irq_window_rechecked=raw_reason==7;
  }
  if(result!=LVS_EXIT||!exit_fields){
   console_sample_quiet=false;observation_deferred=false;
   log_text("OVMF.IRQ unproven_exit result=");log_hex(result);log_text(" status=");log_hex(vm->bsp.native.entry_status);
   uint64_t error=0;if(rd(0x4400,&error)){log_text(" vm_instruction_error=");log_hex(error);}
   log_text(" raw_reason=");log_hex(raw_reason);log_text("\n");
   return fmg_primary_failure(vm,__LINE__);
  }
#ifdef SYLE_FIRMWARE_HALT
  if(entered_halted&&!halt_after_entry(vm->bsp.native.entry_status==1&&!vm->bsp.state.host_dirty&&safe()&&irq_identity(),staged,halt_receipt))return fmg_primary_failure(vm,__LINE__);
  if(entered_halted&&halt_receipt&&!firmware_vm.bsp.halt.halted)perf_wake(halt_entry_event&255);
#endif
#ifdef SYLE_GUEST_SMP
  vm->smp.cycle_clock_burst=vm->smp.handoff&&vm->bsp.legacy_pic.active&&!windowed&&
   !vm->bsp.legacy_pic.window&&!firmware_exception_pending(vm);
#endif
#if defined(SYLE_RUNTIME_PARALLEL)
  vm->smp.cycle_run_peers_after_receipt=run_ap_after_receipt;
#elif defined(SYLE_HOST_PARALLEL)
  vm->smp.cycle_parallel_aps=parallel_aps;
  vm->smp.cycle_run_peers_after_receipt=run_ap_after_receipt;
#endif
  vm->smp.cycle_exit_reason=raw_reason;
  vm->smp.cycle_exit_pending=true;
 return true;
}
static enum vm_round_outcome fmg_run_primary(void *context,uint64_t remaining,uint64_t *consumed){
 struct firmware_vm *vm=context;
 (void)remaining;(void)consumed;
#ifdef SYLE_RUNTIME_PARALLEL
 const bool parallel_l1=vm->smp.cycle_parallel_l1;
 const bool schedule_peers=vm->smp.cycle_schedule_peers;
#elif defined(SYLE_HOST_PARALLEL)
 fmp_cpu_mask parallel_aps=vm->smp.cycle_parallel_aps;
#endif
#ifdef SYLE_RUNTIME_SMP
  if(vm->bsp_halted){
   BSP_BRANCH("bsp_parked");
#ifdef SYLE_RUNTIME_PARALLEL
   if(!fmp_runtime_group(NULL))return fmg_round_failure(vm,__LINE__);
#endif
   return VM_ROUND_YIELD;
  }
#endif
#if defined(SYLE_GUEST_SMP) && defined(SYLE_NESTED_VMX)
  if(vm->nested_enabled&&vm->nested_current->entry.suspended){
#ifdef SYLE_RUNTIME_PARALLEL
   if(schedule_peers&&!fmp_runtime_group(NULL))return fmg_round_failure(vm,__LINE__);
#endif
   if(!vm_clock_sync(vm))return fmg_round_failure(vm,__LINE__);
#ifdef SYLE_WINDOWS_GUEST
   if(!disk_tick(vm)||(firmware_vm.bsp.legacy_pic.active&&!fmg_input(vm)))return fmg_round_failure(vm,__LINE__);
   if(firmware_vm.interrupts.active){
    if(!win_ps2_poll()||
       !firmware_irq_line(vm,4,linux_uart_irq_level(&firmware_vm.devices.state->legacy.uart.uart))||
       !firmware_irq_line(vm,9,vm->devices.state->pci.pm.sci_enabled&&vm->devices.state->pci.pm.timer_irq_enabled&&vm->devices.state->pci.pm.timer_status))
     return fmg_round_failure(vm,__LINE__);
    if(vm->nested_current->entry.halted){
     uint64_t now;uint8_t v;
     win_pmu_interrupt(&vm->bsp.native,&vm->bsp.lapic);
     if(!linux_lapic_poll(0,&now))return fmg_round_failure(vm,__LINE__);
     if(!vm->bsp.lapic.nmi_pending&&
        (!vm->nested_current->entry.halt_if||!guest_apic_select(&vm->bsp.lapic,&v))){
      BSP_BRANCH("nested_wait_irq");
      goto fmg_round_complete;
     }
    }
   }
#endif
   BSP_BRANCH("nested_resume");
#ifdef SYLE_BOOT_PERF
   bsp_nested_runs++;
#endif
   if(!vm->nested_ops.enter_l2_slice||
      vm->nested_ops.enter_l2_slice(vm->nested_ops.ctx,0,1,NULL)!=SYLE_NESTED_CONTINUE)
    return fmg_round_failure(vm,__LINE__);
   goto fmg_round_complete;
  }
#endif
  if(fmg_observed==UINT64_MAX)return fmg_round_failure(vm,__LINE__);
  /* Diagnostic sampling only: independent of guest code and register values.
   * Errors and pending interrupt transitions retain their own logging. */
  vm->trace_quiet=fmg_observed>=16&&(fmg_observed&255)!=0;

  console_sample_quiet=firmware_vm.bsp.irq_session.ready;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
  /* Sample early firmware exits before the interrupt session goes quiet.
   * Rejected exits and the failure path enable their own diagnostics. */
  if(fmg_observed>=16&&(fmg_observed&255))console_sample_quiet=true;
#endif
  /* Bounded diagnostic expansion only; same per-entry execution slice. */
  if(!observation_ok()||!vm_clock_sync(vm)||!disk_tick(vm)||firmware_vm.bsp.firmware_apic.failed||!fag_valid(&firmware_vm.bsp.firmware_apic.device))return fmg_round_failure(vm,__LINE__);
  #ifdef SYLE_DEBUG_L1_PF
  if(!debug_pf_control(&vm->bsp))return fmg_round_failure(vm,__LINE__);
#endif
  struct fcmd_gate entry_debug;
  uint64_t flags;if(firmware_vm.bsp.debug_read.failed||!de_gate(&entry_debug)||!rd(0x6820,&flags)||(flags&0x100))return fmg_round_failure(vm,__LINE__);
#ifdef SYLE_FIRMWARE_DISK
  if(!(firmware_vm.bsp.legacy_pic.active?disk_pic_entry_ok(vm,flags):lpic_entry_ok(&vm->devices.state->pic,flags)))return fmg_round_failure(vm,__LINE__);
#else
  if(!lpic_entry_ok(&vm->devices.state->pic,flags))return fmg_round_failure(vm,__LINE__);
#endif
  uint64_t entry_event,vectoring,pending;
  if(firmware_vm.bsp.firmware_apic.device.lint0_extint_deasserted&&(!flq_pic_quiet(&vm->devices.state->pic)||
   !rd(0x4016,&entry_event)||
#ifdef SYLE_WINDOWS_GUEST
   entry_event!=(firmware_exception_pending(vm)?firmware_exception_info(vm):0)||
#else
   entry_event||
#endif
   (vm->bsp.native.resume&&(!rd(0x4408,&vectoring)||(vectoring&(firmware_vm.bsp.irq_session.ready?UINT64_C(0x80000000):UINT64_MAX))))||
   !rd(0x6822,&pending)||pending)){log_text("OVMF.CLOCK_APIC reject=lint0_entry_contract\n");return fmg_round_failure(vm,__LINE__);}
#ifdef SYLE_FIRMWARE_DISK
  if(firmware_vm.bsp.legacy_pic.active&&!fmg_input(vm)){log_text("OVMF.DISK input_before_reservation_failed\n");return fmg_round_failure(vm,__LINE__);}
#endif
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL) && !defined(SYLE_RUNTIME_PARALLEL)
  /* Let an interrupt handler release its shared HAL lock. A spin, halt or
   * exhausted budget returns the APs to the very next scheduling round. */
  if(firmware_vm.interrupts.active&&parallel_aps&&vm->bsp.lapic.irq.tpr>=0xd0&&
     !firmware_vm.bsp.halt.halted&&fmg_reason!=40&&fmg_reason!=52){
   if(!vm->smp.priority_slots)vm->smp.priority_start=firmware_vm.bsp.firmware_apic.reference;
   if(vm->smp.priority_slots<7&&firmware_vm.bsp.firmware_apic.reference-vm->smp.priority_start<2500){
    vm->smp.priority_slots++;
    parallel_aps=0;
   }else vm->smp.priority_slots=0;
  }else vm->smp.priority_slots=0;
#endif
  bool pic_connected=true;
  unsigned lapic_vector=0;
#ifdef SYLE_GUEST_SMP
  /* IMCR reset mode wires the 8259 directly to BSP INTR. In APIC mode
   * the same physical line instead enters the BSP through LINT0. */
  if(vm->smp.handoff&&vm->smp.imcr)pic_connected=(vm->bsp.lapic.irq.svr&0x100)&&((vm->bsp.lapic.lvt[3]&0x10700)==0x700);
#endif
  (void)pic_connected;
  uint64_t irq_attempt=0,window_attempt=0;bool staged=false,windowed=false;
#ifdef SYLE_FIRMWARE_HALT
  bool halt_receipt=false;
#endif
#ifdef SYLE_FIRMWARE_DISK
  if(firmware_exception_pending(vm)){if(!firmware_exception_entry(vm))return fmg_round_failure(vm,__LINE__);}else
#ifdef SYLE_WINDOWS_GUEST
  if(firmware_vm.interrupts.active){if(!win_irq_before(&lapic_vector))return fmg_round_failure(vm,__LINE__);}else
#endif
  if(firmware_vm.bsp.legacy_pic.active){
#ifdef SYLE_GUEST_SMP
   if(vm->smp.handoff&&!firmware_vm.bsp.legacy_pic.window&&!linux_lapic_before(0,&lapic_vector))return fmg_round_failure(vm,__LINE__);
#endif
   if(!disk_tick(vm)||(!lapic_vector&&pic_connected&&!disk_pic_before(vm,&staged)))return fmg_round_failure(vm,__LINE__);
  }else
#endif
  if(firmware_vm.bsp.irq_session.ready){
   struct lei_snapshot snapshot;uint32_t primary;bool priority;
   if(!irq_snapshot(&snapshot,&primary)||!fiap_select(&firmware_vm.bsp.firmware_apic.device,&firmware_vm.bsp.irq_session,&priority))return fmg_round_failure(vm,__LINE__);
   if(!firmware_vm.bsp.irq_window.ready&&!fiw_init(&firmware_vm.bsp.irq_window,host_pool.bsp.host.vmcs.page,host_pool.bsp.host.vmcs.page,primary,host_pool.bsp.host.caps.primary))return fmg_round_failure(vm,__LINE__);
   enum fiw_result gate=fiw_before(&firmware_vm.bsp.irq_window,host_pool.bsp.host.vmcs.page,host_pool.bsp.host.vmcs.page,primary,
      firmware_vm.bsp.irq_session.owner.pending,priority,&snapshot,0,irq_write,&window_attempt);
if(!firmware_vm.trace_quiet || gate!=FIW_WAIT || firmware_vm.bsp.irq_session.owner.pending || firmware_vm.bsp.irq_session.owner.in_service){
   log_text("OVMF.IRQ window_gate=");log_hex((uint64_t)(int64_t)gate);
   log_text(" pending=");log_hex(firmware_vm.bsp.irq_session.owner.pending);log_text(" priority_ready=");log_hex(priority);
   log_text(" actual_primary=");log_hex(primary);log_text("\n");
 }
   if(gate==FIW_FATAL)return fmg_round_failure(vm,__LINE__);
   if(gate==FIW_ARMED)windowed=true;
   if(gate==FIW_READY){
    if(ftis_before(&firmware_vm.bsp.irq_session,host_pool.bsp.host.vmcs.page,host_pool.bsp.host.vmcs.page,&snapshot,0,irq_write,&irq_attempt)!=FTIS_STAGED)return fmg_round_failure(vm,__LINE__);
    staged=true;
   }
  }
#ifdef SYLE_WINDOWS_GUEST
  if(!win_tsc_update(&win_bsp_tsc,firmware_vm.tsc.adjustment,vm->bsp.mode.ia32e))return fmg_round_failure(vm,__LINE__);
#endif
  uint64_t quantum=UINT64_C(1)<<24;
#ifdef SYLE_GUEST_SMP
  if(vm->smp.handoff)quantum=UINT64_C(1)<<20;
#ifdef SYLE_WINDOWS_GUEST
  if(firmware_vm.interrupts.native_pause)quantum=UINT64_C(1)<<17;
#endif
#endif
  if(!wr(0x482e,quantum>>host_pool.bsp.host.caps.timer_shift?quantum>>host_pool.bsp.host.caps.timer_shift:1))return fmg_round_failure(vm,__LINE__);
  if(!firmware_vm.bsp.legacy_pic.active&&firmware_vm.bsp.irq_session.ready){
   uint64_t entry_info,error,length;
   if(!irq_identity()||!rd(0x4016,&entry_info)||!rd(0x4018,&error)||!rd(0x401a,&length)||
      entry_info!=(
#ifdef SYLE_WINDOWS_GUEST
       firmware_exception_pending(vm)?firmware_exception_info(vm):lapic_vector==2?UINT64_C(0x80000202):lapic_vector?(UINT64_C(0x80000000)|lapic_vector):
#endif
       staged?UINT64_C(0x80000020):0)||error||length)return fmg_round_failure(vm,__LINE__);
   if(staged){log_text("OVMF.IRQ staged_entry_readback=");log_hex(entry_info);log_text(" error_length_zero1 VMCS_profile_verified1\n");}
  }
  if(!observation_ok()){mode_commit_failed();return fmg_round_failure(vm,__LINE__);}
#ifdef SYLE_FIRMWARE_HALT
  if(!halt_entry_check()){log_text("OVMF.HLT entry_state_rejected\n");mode_commit_failed();return fmg_round_failure(vm,__LINE__);}
  bool entered_halted=firmware_vm.bsp.halt.halted;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL) && !defined(SYLE_RUNTIME_PARALLEL)
  /* A halted BSP has no work until a vector is deliverable. Let runnable
   * peers use their VMCS owners; poll again before attempting a BSP wake. */
  if(entered_halted&&parallel_aps&&firmware_vm.interrupts.active&&!lapic_vector&&!firmware_exception_pending(vm)&&
     !staged&&!windowed&&!firmware_vm.bsp.legacy_pic.window){
   BSP_BRANCH("halt_run_peers");
   if(!firmware_ap_group(parallel_aps,NULL))return fmg_round_failure(vm,__LINE__);
   goto fmg_round_complete;
  }
#endif
#ifdef SYLE_RUNTIME_SMP
  /* Poll the devices and settle the empty PIC reservation without
   * spending a preemption quantum in a halted BSP VMCS. */
  if(FW_CPU_COUNT>8&&entered_halted&&vm->smp.handoff&&firmware_vm.bsp.legacy_pic.active&&
     !staged&&!lapic_vector&&!firmware_vm.bsp.legacy_pic.window&&!firmware_exception_pending(vm)){
   if(pic_connected&&!lpr_after(&firmware_vm.bsp.legacy_pic.runtime,&firmware_vm.devices.state->legacy.master,PMG_NO_ENTRY,0,0,0,irq_write))
    return fmg_round_failure(vm,__LINE__);
   BSP_BRANCH("skip_idle_bsp");
   vm->smp.idle_bsp_skips++;
#ifdef SYLE_RUNTIME_PARALLEL
   if(!fmp_runtime_group(NULL))return fmg_round_failure(vm,__LINE__);
#endif
   goto fmg_round_complete;
  }
#endif
#endif
#ifdef SYLE_FIRMWARE_CONSOLE
#ifdef SYLE_FIRMWARE_DISK
  if(!firmware_vm.bsp.legacy_pic.active&&!fmg_input(vm)){log_text("OVMF.CONSOLE input_error\n");return fmg_round_failure(vm,__LINE__);}
#else
  if(!console_poll()){log_text("OVMF.CONSOLE input_error\n");return fmg_round_failure(vm,__LINE__);}
#endif
#endif
#if defined(SYLE_BOOT_PERF) && defined(SYLE_FIRMWARE_HALT)
  uint64_t halt_entry_event=0;
  if(entered_halted)(void)rd(0x4016,&halt_entry_event);
#endif
  if(!firmware_vcpu_entry_events_valid(&vm->bsp))return fmg_round_failure(vm,__LINE__);
  BSP_BRANCH("run_bsp");
  vm->bsp.native.entry_status=UINT32_MAX;
  struct fmg_primary_entry entry={.vm=vm,.remaining=remaining,.consumed=consumed,
   .irq_attempt=irq_attempt,.window_attempt=window_attempt,.lapic_vector=lapic_vector,
   .pic_connected=pic_connected,.staged=staged,.windowed=windowed,.result=LVS_BAD_STATE};
#ifdef SYLE_FIRMWARE_HALT
  entry.halt_receipt=halt_receipt;entry.entered_halted=entered_halted;
#endif
#if defined(SYLE_BOOT_PERF) && defined(SYLE_FIRMWARE_HALT)
  entry.halt_entry_event=halt_entry_event;
#endif
#ifdef SYLE_RUNTIME_PARALLEL
  entry.parallel_l1=parallel_l1;entry.schedule_peers=schedule_peers;
#elif defined(SYLE_HOST_PARALLEL)
  entry.parallel_aps=parallel_aps;
#endif
  const struct vm_entry_ops ops={&entry,fmg_execute_primary,fmg_settle_primary};
  if(!syle_vm_ctx_entry(vm->vm_handle,&ops))return fmg_round_failure(vm,__LINE__);
 goto fmg_round_complete;
fmg_round_complete:
 return VM_ROUND_CONTINUE;
}

#ifdef SYLE_GUEST_SMP
static bool fmg_clock_burst_eligible(void *context){
 struct firmware_vm *vm=context;
 return linux_clock_read_exit(vm->smp.cycle_exit_reason);
}
static bool fmg_clock_burst_dispatch(void *context){
 struct firmware_vm *vm=context;
 return dispatch(vm->smp.cycle_exit_reason);
}
static bool fmg_clock_burst_enter(void *context){
 struct firmware_vm *vm=context;
 if(!firmware_vcpu_entry_events_valid(&vm->bsp))return false;
 vm->bsp.native.resume=1;vm->bsp.native.entry_status=UINT32_MAX;
 enum lvs_result result;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
 result=win_run(0,&vm->bsp.state,&vm->bsp.state_ops);
#else
 result=firmware_run_cpu(0,0,&vm->bsp.state,&vm->bsp.state_ops,0,0);
#endif
 if(!safe())fatal();
#ifdef SYLE_WINDOWS_GUEST
 if(result==LVS_EXIT&&vm->bsp.native.entry_status==1&&vm->bsp.native_paging&&!win_sync_paging(&vm->bsp.mode))return false;
#endif
 struct vm_exit_receipt receipt;
 if(result!=LVS_EXIT||vm->bsp.native.entry_status!=1||
    !vm_exit_receipt_read(&vm->bsp.exit,0,host_pool.bsp.host.vmcs.page,&receipt))return false;
 vm->smp.cycle_exit_reason=receipt.reason;
#ifdef SYLE_WINDOWS_GUEST
 if(firmware_vm.interrupts.active)win_tpr_readback(bsp_clock_readback);
#endif
 return true;
}
#endif
static enum vm_round_outcome fmg_clock_burst(void *context,uint64_t remaining,uint64_t *consumed){
 struct firmware_vm *vm=context;
 (void)vm;(void)remaining;(void)consumed;
#ifdef SYLE_GUEST_SMP
 if(vm->smp.cycle_exit_pending&&vm->smp.cycle_clock_burst){
  const struct vm_burst_ops ops={vm,fmg_clock_burst_eligible,fmg_clock_burst_dispatch,fmg_clock_burst_enter};
  if(!syle_vm_ctx_burst(vm->vm_handle,&ops,3,&fmg_observed,consumed))return fmg_round_failure(vm,__LINE__);
 }
#endif
 return VM_ROUND_CONTINUE;
}

static enum vm_round_outcome fmg_complete_peers(void *context,uint64_t remaining,uint64_t *consumed){
 struct firmware_vm *vm=context;
 (void)remaining;(void)consumed;
 if(!vm->smp.cycle_exit_pending)return VM_ROUND_CONTINUE;
#ifdef SYLE_RUNTIME_PARALLEL
 const bool parallel_l1=vm->smp.cycle_parallel_l1;
 const bool schedule_peers=vm->smp.cycle_schedule_peers;
 const bool run_ap_after_receipt=vm->smp.cycle_run_peers_after_receipt;
#elif defined(SYLE_HOST_PARALLEL)
 fmp_cpu_mask parallel_aps=vm->smp.cycle_parallel_aps;
 const bool run_ap_after_receipt=vm->smp.cycle_run_peers_after_receipt;
#endif
#ifdef SYLE_RUNTIME_PARALLEL
  if(parallel_l1){
   /* CPU 0 also owns vCPUs 4, 8, ... . Let them run even while the
    * BSP stays runnable or waits in an interrupt-disabled spin loop. */
   if(schedule_peers&&(run_ap_after_receipt||(vm->smp.local_ap_turn&&FW_CPU_COUNT>FMP_HOST_CPUS))&&
      !fmp_runtime_group(NULL))return fmg_round_failure(vm,__LINE__);
   if(schedule_peers)vm->smp.local_ap_turn=!vm->smp.local_ap_turn;
  }
#elif defined(SYLE_HOST_PARALLEL)
  if(run_ap_after_receipt){
#ifdef SYLE_WINDOWS_GUEST
   /* Recheck the pre-entry candidate mask after committing the BSP receipt.
    * The group commits all AP receipts before dispatching any peer's IPI. */
   for(unsigned id=1;id<FW_CPU_COUNT;id++)
    if(!vm->aps[id-1].runnable)parallel_aps&=~(fmp_cpu_bit(id));
   if(parallel_aps&(parallel_aps-1)){
#ifdef SYLE_TRACE_WINDOWS_IPI
    win_post_receipt_group=true;
#endif
    if(!vm_clock_sync(vm)||!firmware_ap_group(parallel_aps,NULL))return fmg_round_failure(vm,__LINE__);
#ifdef SYLE_TRACE_WINDOWS_IPI
    win_post_receipt_group=false;
#endif
   }else
#endif
   {
    for(unsigned id=1;id<FW_CPU_COUNT;id++){
     if(!(parallel_aps&(fmp_cpu_bit(id))))continue;
     vm->selected_ap=id;
     if((vm->aps[vm->selected_ap-1]).runnable&&!firmware_ap_step())return fmg_round_failure(vm,__LINE__);
    }
    vm->selected_ap=1;
   }
  }
#endif
 return VM_ROUND_CONTINUE;
}

static enum vm_round_outcome fmg_dispatch_primary(void *context,uint64_t remaining,uint64_t *consumed){
 struct firmware_vm *vm=context;
 (void)remaining;(void)consumed;
 if(!vm->smp.cycle_exit_pending)return VM_ROUND_CONTINUE;
  fmg_reason=vm->smp.cycle_exit_reason;
  if(!vm_clock_sync(vm))return fmg_round_failure(vm,__LINE__);
  uint64_t rip=0,q=0;
  if(fmg_reason!=1&&fmg_reason!=7&&fmg_reason!=37&&fmg_reason!=43){
  rd(0x681e,&rip);rd(0x6400,&q);
  if(!firmware_vm.trace_quiet){
  log_text("OVMF.CLOCK_APIC exit reason=");log_hex(fmg_reason);log_text(" rip=");log_hex(rip);log_text(" qual=");log_hex(q);log_text(" cr0=");log_hex(vm->bsp.mode.cr0);log_text(" cr4=");log_hex(vm->bsp.mode.cr4);log_text(" efer=");log_hex(vm->bsp.mode.efer);log_text(" rax=");log_hex(vm->bsp.native.gpr[0]);log_text(" rcx=");log_hex(vm->bsp.native.gpr[2]);if(fmg_reason==48){uint64_t gpa=0;rd(0x2400,&gpa);log_text(" gpa=");log_hex(gpa);}log_text("\n");
  }
  }
  if(fmg_reason>UINT16_MAX||!dispatch(fmg_reason)){
   console_sample_quiet=false;io_instruction_diag(rip);log_text("OVMF.DISK rejected_rax=");log_hex(vm->bsp.native.gpr[0]);log_text(" rcx=");log_hex(vm->bsp.native.gpr[2]);log_text(" rdx=");log_hex(vm->bsp.native.gpr[3]);log_text("\n");log_text("OVMF.PM_DELAY dispatch_rejected reason=");log_hex(fmg_reason);log_text(" rip=");log_hex(rip);log_text(" qual=");log_hex(q);log_text("\n");return fmg_round_failure(vm,__LINE__);
  }

  vm->bsp.native.resume=1;
  fmg_observed++;
  vm->smp.cycle_exit_pending=false;
#ifdef SYLE_WINDOWS_GUEST
#ifdef SYLE_FIRMWARE_PERSISTENT
  if(pci_pt_active()&&firmware_vm.interrupts.active){
   static uint64_t pci_pt_next_dump;
   static unsigned pci_pt_dumps;
   if(firmware_vm.bsp.firmware_apic.reference>=pci_pt_next_dump){
    if(pci_pt_next_dump){
     pci_pt_log_status();
#ifndef SYLE_BOOT_PERF
     host_log_checkpoint();
#endif
     if(pci_pt_dumps<4u)pci_pt_dumps++;
    }
    pci_pt_next_dump=firmware_vm.bsp.firmware_apic.reference+(pci_pt_dumps<4u?UINT64_C(150000000):UINT64_C(600000000));
   }
  }
#endif
#ifdef SYLE_HOST_PARALLEL
  if(vm->devices.state->pci.pm.poweroff)return VM_ROUND_POWER_OFF;
#else
  if(vm->devices.state->pci.pm.poweroff){
   extern void log_output_mode(unsigned);
   log_output_mode(0);
   log_text("\nWIN.ACPI_S5_SHUTDOWN flushing storage and logs...\n");
#ifdef SYLE_FIRMWARE_PERSISTENT
   pci_pt_log_status();
   if(!firmware_vm.devices.backing.store.flush(firmware_vm.devices.backing.store.ctx)||!pci_pt_quiesce_restart())
    return fmg_round_failure(vm,__LINE__);
   host_log_checkpoint();
   if(!pci_pt_shutdown())return fmg_round_failure(vm,__LINE__);
#endif
   if(!fwb_kvm_environment()){
    log_text("WIN.ACPI_S5_SHUTDOWN bare-metal reboot via 0xCF9...\n");
    __asm__ volatile("outb %0,%1"::"a"((uint8_t)0x06),"Nd"((uint16_t)0xcf9):"memory");
    for(;;)__asm__ volatile("cli;hlt");
   }
   return fmg_round_failure(vm,__LINE__);
  }
#endif
#endif
  if(fmg_io_failed)return fmg_round_failure(vm,__LINE__);
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
  if(vm->platform_control.reboot)return VM_ROUND_RESET;
#else
  if(vm->platform_control.reboot)return fmg_round_failure(vm,__LINE__);
#endif

 return VM_ROUND_CONTINUE;
}

#include "../../hvpp/boot/managed_runtime.h"
/* End-of-translation-unit lifecycle adapter for the frozen firmware engine. */
#undef log_text
#undef log_hex
#include "../firmware_managed.h"
#ifdef SYLE_FIRMWARE_GRAPHICS
#include "../firmware_display.h"
#endif
#ifdef SYLE_NESTED_VMX
static void nested_irq0_report(void){
 log_text("NESTED.irq0 samples=");log_hex(firmware_vm.nested_current->irq0_cost.samples);
 log_text(" ticks_100ns=");log_hex(firmware_vm.nested_current->irq0_cost.elapsed);
 log_text(" at_least_4ms=");log_hex(firmware_vm.nested_current->irq0_cost.over_period);
 log_text(" l1_vmx_ops=");log_hex(firmware_vm.nested_current->irq0_cost.ops_total);log_text("\n");
}
#endif
#include "../../hvpp/vm/guest_control.h"
#include "../core/instance.h"
#include "../../include/syle/host_context.h"
#ifdef SYLE_FIRMWARE_PERSISTENT
#include "../../include/syle/host_dma.h"
#endif

#ifdef SYLE_BOOT_PERF
static bool persistent_checkpoint(void *context){(void)context;return host_log_checkpoint();}
static bool persistent_job_irq(void *context,bool level){return persistent_irq(context,level);}
static uint64_t persistent_job_clock(void *context){(void)context;return fmp_tsc();}
static void persistent_shutdown_flushed(void *context){(void)context;log_text("FMG.S5_DISK_FLUSHED\n");}
static void persistent_job(void *context){
 struct firmware_vm *vm=context;
 const struct firmware_block_work_ops ops={
  .context=vm,.checkpoint=persistent_checkpoint,.irq=persistent_job_irq,
  .clock=persistent_job_clock,.shutdown_flushed=persistent_shutdown_flushed,
 };
 firmware_block_work_run(&vm->devices.state->block_work,vm->devices.disk,&vm->devices.backing.store,&ops);
}
/* firmware_boot_perf_begin */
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
 perf_number(" gen=",firmware_vm.control.generation);
 perf_number(" tsc=",ticks);
}
static void perf_mark(const char *stage){
 perf_header("BOOT",fmp_tsc());
 log_text(" stage=");log_text(stage);log_text("\n");
}
/* Only synchronous host initialization stages use this checkpoint. */
static void perf_early_mark(const char *stage){
 perf_mark(stage);
 if(firmware_vm.devices.backing.usb)host_log_checkpoint();
}
/* Sample completed BOT commands. Yield time overlaps the three wire phases. */
static void perf_usb_commands(void){
 host_block_report_cost(&firmware_vm.devices.backing,firmware_vm.control.generation,fmp_tsc());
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
 return (struct bsp_event){kind,fmp_tsc(),rip,vector,source,firmware_vm.bsp.firmware_apic.device.apic.irq.tpr};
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
 irq_trace.wake=bsp_event("wake",vector,0,firmware_vm.bsp.halt.resume_rip);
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
 if(!clock_source.sample(clock_source.ctx,&now)||now.epoch!=firmware_vm.bsp.firmware_apic.epoch||
    now.tsc<bsp_watch.since||now.tsc-bsp_watch.since<UINT64_C(50000000))return false;
 size_t len;
 krnl_log_buffer(&len);
 bsp_watch.log_position=krnl_log_base()+len;
 perf_header("BSP_STALL",fmp_tsc());
 perf_number(" idle100ns=",now.tsc-bsp_watch.since);
 log_text(" branch=");log_text(bsp_branch);
 perf_number(" exits=",fmg_observed);perf_number(" last_exit=",fmg_reason);
 perf_number(" halted=",firmware_vm.bsp.halt.halted);
#ifdef SYLE_RUNTIME_SMP
 perf_number(" parked=",firmware_vm.bsp_halted);
#endif
 perf_vmcs_field(" rip=",0x681e);perf_vmcs_field(" rflags=",0x6820);
 perf_vmcs_field(" activity=",0x4826);perf_vmcs_field(" blocking=",0x4824);
 perf_vmcs_field(" entry_event=",0x4016);
#ifdef SYLE_NESTED_VMX
 if(firmware_vm.nested_enabled&&firmware_vm.nested[0].entry.suspended){
  perf_number(" nested_halted=",firmware_vm.nested[0].entry.halted);
  perf_number(" nested_if=",firmware_vm.nested[0].entry.halt_if);
  /* The normal VMCS is L1's. Read the parked L2 RIP separately. */
  if(FW_SWITCH(host_pool.bsp.host.vmcs.page,firmware_vm.nested[0].cpu.page)){
   perf_vmcs_field(" l2_rip=",0x681e);
   if(!FW_SWITCH(firmware_vm.nested[0].cpu.page,host_pool.bsp.host.vmcs.page))fatal();
  }else log_text(" l2_rip=unavailable");
 }
#endif
 const struct guest_apic *apic=&firmware_vm.bsp.firmware_apic.device.apic;
#ifdef SYLE_GUEST_SMP
 if(firmware_vm.smp.handoff)apic=&firmware_vm.bsp.lapic;
#endif
 if(firmware_vm.interrupts.active)apic=&firmware_vm.bsp.lapic;
 uint8_t vector=0;
 bool eligible=guest_apic_select(apic,&vector);
 perf_number(" lapic_eligible=",eligible);perf_number(" vector=",vector);
 perf_number(" nmi=",apic->nmi_pending);perf_number(" tpr=",apic->irq.tpr);
 perf_number(" ppr=",lapic_ppr(&apic->irq));perf_number(" svr=",apic->irq.svr);
 for(unsigned i=0;i<8;i++)perf_number(i?",":" irr_lo_to_hi=",apic->irq.irr[i]);
 for(unsigned i=0;i<8;i++)perf_number(i?",":" isr_lo_to_hi=",apic->irq.isr[i]);
 perf_number(" timer_armed=",apic->timer.armed);perf_number(" timer_lvt=",apic->timer.lvt);
 perf_number(" pic_irr=",firmware_vm.devices.state->legacy.master.irr);perf_number(" pic_imr=",firmware_vm.devices.state->legacy.master.imr);
 perf_number(" pic_window=",firmware_vm.bsp.legacy_pic.window);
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
/* Read-only symbol profile for nt 26100.7462 and BasicDisplay 26100.4202.
 * All addresses are guest addresses. Use the kernel address space even when
 * sampled at a user exit. Never substitute the firmware RAMFB for a missing
 * Windows blit destination. */
static uint64_t display_system_root,display_pdo;

static bool display_read(struct fmm_memory *m,uint64_t va,void *dst,unsigned size){
 if(va<UINT64_C(0xffff800000000000)||va>UINT64_MAX-size)return false;
 while(size){
  uint64_t gpa;
  unsigned chunk=4096-(unsigned)(va&4095);
  if(chunk>size)chunk=size;
  if(!fmm_translate(m,va,FMM_READ,&gpa)||!fwm_read_ram(&firmware_vm.memory,gpa,dst,chunk))return false;
  va+=chunk;dst=(uint8_t *)dst+chunk;size-=chunk;
 }
 return true;
}
static bool display_image(struct fmm_memory *m,uint64_t base,uint32_t stamp,uint32_t size){
 uint16_t mz;uint32_t off,signature,time,image_size;
 return display_read(m,base,&mz,2)&&mz==0x5a4d&&
        display_read(m,base+0x3c,&off,4)&&off<4096&&
        display_read(m,base+off,&signature,4)&&signature==0x4550&&
        display_read(m,base+off+8,&time,4)&&time==stamp&&
        display_read(m,base+off+0x50,&image_size,4)&&image_size==size;
}
/* Find the FDO attached to a started BasicDisplay PDO. DriverStart and the
 * miniport context's PDO back-pointer validate the chain at each sample. */
static uint64_t display_adapter(struct fmm_memory *m,uint64_t pdo){
 uint64_t dev,driver,image,ext,ctx,owner;
 if(!display_read(m,pdo+0x18,&dev,8))return 0;
 for(unsigned i=0;dev&&i<8;i++){
  if(display_read(m,dev+8,&driver,8)&&display_read(m,driver+0x18,&image,8)&&
     display_image(m,image,0x9c875403,0x1a000)&&display_read(m,dev+0x40,&ext,8)&&
     display_read(m,ext+0x30,&ctx,8)&&display_read(m,ctx,&owner,8)&&owner==pdo)return ctx;
  if(!display_read(m,dev+0x18,&dev,8))break;
 }
 return 0;
}
static uint64_t display_find_adapter(struct fmm_memory *m,uint64_t nt){
 uint64_t ctx=display_pdo?display_adapter(m,display_pdo):0;
 if(ctx)return ctx;
 uint64_t node,stack[32];unsigned depth=0;
 if(!display_read(m,nt+0xf8b400,&node,8))return 0; /* IopRootDeviceNode */
 for(unsigned seen=0;node&&seen<256;seen++){
  uint64_t pdo,child,sibling;
  if(display_read(m,node+32,&pdo,8)&&(ctx=display_adapter(m,pdo))){
   display_pdo=pdo;return ctx;
  }
  if(!display_read(m,node,&sibling,8)||!display_read(m,node+8,&child,8))break;
  if(child&&sibling){if(depth==32)break;stack[depth++]=sibling;}
  node=child?child:sibling?sibling:depth?stack[--depth]:0;
 }
 return 0;
}
static void perf_windows_display(void){
 uint64_t nt=firmware_vm.bsp.state.guest.msr[1]-0xbb3200; /* KiSystemCall64Shadow */
 struct fmm_memory m={.memory=&firmware_vm.memory,.cr0=0x80050033,.cr4=0x620,.efer=0xd01,
                      .cs_selector=0x10,.cs_ar=0xa09b,.cr3=display_system_root};
 if(!display_image(&m,nt,0x9ab641ba,0x1450000)){
  if(!rd(0x6802,&m.cr3)||!display_image(&m,nt,0x9ab641ba,0x1450000)){
   log_text(" win_display=kernel_unavailable");return;
  }
  uint64_t system,root;
  if(display_read(&m,nt+0xfc5ab0,&system,8)&&display_read(&m,system+40,&root,8))
   display_system_root=root;
 }
 uint64_t boot;
 if(display_read(&m,nt+0xeeff30,&boot,8))perf_number(" win_boot_gpa=",boot);
 uint64_t ctx=display_find_adapter(&m,nt),mapped,physical,gpa;uint32_t flags;
 if(!ctx||!display_read(&m,ctx+0x300,&physical,8)||!display_read(&m,ctx+0x314,&flags,4)||
    !display_read(&m,ctx+0x328,&mapped,8)){log_text(" win_display=adapter_unavailable");return;}
 perf_number(" win_mode_gpa=",physical);perf_number(" win_blit_va=",mapped);
 perf_number(" win_mode_flags=",flags);
 if(!mapped){log_text(" win_display=unmapped");return;}
 if(!fmm_translate(&m,mapped,FMM_READ,&gpa)){log_text(" win_display=translation_unavailable");return;}
 perf_number(" win_blit_gpa=",gpa);log_text(" win_display=mapped");
}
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
 firmware_vm.devices.state->block_work.ticks=0;firmware_vm.devices.state->block_work.max_ticks=0;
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
 perf_number(" ramfb_gpa=",firmware_vm.devices.state->firmware_config.graphics.config.address);
 perf_number(" ramfb_gen=",firmware_vm.devices.state->firmware_config.graphics.configurations);
 perf_number(" sampled_gpa=",d->source_gpa);
 perf_number(" sampled_gen=",d->source_generation);
 perf_number(" rgb_hash=",d->last_hash);
#ifdef SYLE_TRACE_DISPLAY
 perf_windows_display();
#endif
 perf_number(" exits=",fmg_observed);
 perf_number(" key_ready=",firmware_vm.devices.state->ps2.key_ready);perf_number(" key_reads=",firmware_vm.devices.state->ps2.key_reads);
 perf_number(" last_key_ref=",firmware_vm.devices.state->ps2.last_key_ref);
 perf_number(" read_ticks=",firmware_vm.devices.disk->read_ticks);perf_number(" write_ticks=",firmware_vm.devices.disk->write_ticks);
 perf_number(" flush_ticks=",firmware_vm.devices.disk->flush_ticks);
 uint64_t host_writes;
 if(host_block_write_commands(&firmware_vm.devices.backing,&host_writes))perf_number(" usb_writes=",host_writes);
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
 if(!perf_irq_seen&&firmware_vm.interrupts.active){perf_irq_seen=true;perf_mark("firmware_vm.interrupts");}
 if(!perf_frame_seen&&display.frames){perf_frame_seen=true;perf_mark("first_scanout");}
 if(!perf_user_seen&&(win_user_cpuid_seen||win_user_pause_seen)){perf_user_seen=true;perf_mark("user_mode_exit");}
 uint64_t ref=firmware_vm.bsp.firmware_apic.reference;
 bool dump=perf_screen(&display,ref);
 if(perf_bsp_watch(ref))dump=true;
 if(firmware_vm.devices.state->block_work.checkpoint_failed){screen_trace.last_dump=0;firmware_vm.devices.state->block_work.checkpoint_failed=false;}
 if(!perf_checkpoint)perf_ref_origin=ref;
 if(perf_checkpoint>=sizeof seconds/sizeof seconds[0]||
    ref-perf_ref_origin<(uint64_t)seconds[perf_checkpoint]*10000000)goto persist;
 perf_checkpoint++;
 struct lhc_sample sample;
 if(clock_source.sample(clock_source.ctx,&sample)&&sample.epoch==firmware_vm.bsp.firmware_apic.epoch)ref=sample.tsc;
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
 perf_number(" reads=",firmware_vm.devices.disk->reads);
 perf_number(" writes=",firmware_vm.devices.disk->writes);
 perf_number(" writeback=",firmware_vm.devices.disk->backend.writeback);
 perf_number(" flushes=",firmware_vm.devices.disk->flushes);
 perf_number(" disk_ticks=",firmware_vm.devices.state->block_work.ticks);
 perf_number(" max_notify_ticks=",firmware_vm.devices.state->block_work.max_ticks);
 perf_number(" frames=",display.frames);
 perf_number(" draw_ticks=",display.present_ticks);
 log_text("\n");
 dump=true;
persist:
 if(dump){
  if(firmware_vm.devices.backing.usb)firmware_vm.devices.state->block_work.checkpoint_pending=true;
  screen_trace.last_dump=firmware_vm.bsp.firmware_apic.reference;
 }
}
#endif
static void fmg_emit(uint8_t b){
 if(!firmware_control_emit(&firmware_vm.control,b))fmg_io_failed=true;
}
static bool fmg_input(struct firmware_vm *vm){
 (void)disk_input; /* The managed profile never consumes the host serial port. */
 uint8_t b;if(!firmware_control_peek(&vm->control,&b))return true;
 if(vm->bsp.legacy_pic.active){
  if(vm->devices.state->legacy.uart.uart.rc)return true;
  bool accepted=false;if(!lpd_send(&vm->devices.state->legacy,b,&accepted)||!accepted)return false;
 }else{
  if(!vm->devices.state->console.command||vm->devices.state->console.uart.rc||(vm->devices.state->console.uart.mcr&16))return true;
  if(!fcon_receive(&vm->devices.state->console,b))return false;
 }
 firmware_control_consume(&vm->control);return true;
}
static struct host_context fmg_enter(void){
 struct host_context s={0};
 if(!host_context_enter(&s))fatal();
#ifdef SYLE_HOST_PARALLEL
 if(!FW_QUIESCENT())fatal();
#endif
 return s;
}
static void fmg_leave(struct host_context*s){if(!host_context_leave(s))fatal();}
/* firmware_host_pool_begin */
static void fmg_hp_enter(void *ctx){*(struct host_context *)ctx=fmg_enter();}
static void fmg_hp_leave(void *ctx){fmg_leave(ctx);}
static uint64_t fmg_hp_allocated_pages(void *ctx){(void)ctx;return pmm_get_stats().allocated_pages;}
static bool fmg_hp_reset_bsp_closed(void *ctx){(void)ctx;return firmware_cpu_reset_closed(&host_pool.bsp);}
static bool fmg_hp_bind_and_open_bsp(void *ctx){
 (void)ctx;
#ifdef SYLE_HOST_PARALLEL
 if(!host_pool.count||!lvb_bind_owned(&host_pool.bsp.backend,&memory_ops,&host_pool.bsp.ops,false)||
    !lvb_is_owner(&host_pool.bsp.backend)||host_pool.bsp.backend.apic_id!=host_pool.bsp_id)return false;
#else
 if(!lvb_bind(&host_pool.bsp.backend,&memory_ops,&host_pool.bsp.ops))return false;
#endif
 return enable()&&lvh_open_cpu(&host_pool.bsp.host,&host_pool.bsp.ops);
}
#ifdef SYLE_HOST_PARALLEL
static bool fmg_hp_acquire_ap(void *ctx,unsigned id){(void)ctx;return fmp_call(id,FMP_ACQUIRE,0,0);}
static bool fmg_hp_ap_needs_close(void *ctx,unsigned id){
 (void)ctx;
 const struct firmware_cpu_session *s=&host_pool.aps[id-1].session;
 return s->backend.bound||s->control.vmxe_changed;
}
static bool fmg_hp_close_ap(void *ctx,unsigned id){(void)ctx;return fmp_call(id,FMP_CLOSE,0,0);}
#endif
static bool fmg_hp_close_bsp(void *ctx){(void)ctx;return close_bsp_cpu();}
static struct syle_host_pool_ops fmg_hp_ops(struct host_context *saved){
 return (struct syle_host_pool_ops){
  .ctx=saved,.enter=fmg_hp_enter,.leave=fmg_hp_leave,.allocated_pages=fmg_hp_allocated_pages,
  .reset_bsp_closed=fmg_hp_reset_bsp_closed,.bind_and_open_bsp=fmg_hp_bind_and_open_bsp,
#ifdef SYLE_HOST_PARALLEL
  .acquire_ap=fmg_hp_acquire_ap,.ap_needs_close=fmg_hp_ap_needs_close,.close_ap=fmg_hp_close_ap,
#endif
  .close_bsp=fmg_hp_close_bsp,
 };
}
static unsigned fmg_hp_cpu_count(void){
#ifdef SYLE_HOST_PARALLEL
 return FMP_HOST_CPUS;
#else
 return 1;
#endif
}
static int fmg_acquire_cpus(void *ctx){
 if(ctx!=&host_pool||firmware_vm.control.owned)return 1;
 struct host_context saved;
 const struct syle_host_pool_ops ops=fmg_hp_ops(&saved);
 return syle_host_pool_acquire_cpus(&host_pool.resources,&ops,fmg_hp_cpu_count());
}
static int fmg_release_cpus(void *ctx){
 if(ctx!=&host_pool||firmware_vm.control.owned||firmware_vm.bsp.state.host_dirty)return 1;
 struct host_context saved;
 const struct syle_host_pool_ops ops=fmg_hp_ops(&saved);
 return syle_host_pool_release_cpus(&host_pool.resources,&ops,fmg_hp_cpu_count());
}
static const struct hv_instance_resources fmg_resources={fmg_acquire_cpus,fmg_release_cpus};
/* firmware_host_pool_end */
/* Diagnostics follow the selected execution owner, including an AP or L2.
 * A retained VMXON session alone does not provide readable VMCS fields. */
static bool fmg_vmcs_selected(void){
 const struct firmware_cpu_session *session=&host_pool.bsp;
#ifdef SYLE_HOST_PARALLEL
 if(!host_pool.count||host_pool.selected>=FW_CPU_COUNT)return false;
 unsigned owner=fmp_owner(host_pool.selected);
 if(owner)session=&host_pool.aps[owner-1].session;
#endif
 return session->host.cpu.active&&session->backend.bound&&
        session->backend.active&&session->backend.current;
}
#ifdef SYLE_WINDOWS_GUEST
/* Inspect a stopped Windows queue before teardown. Read only ring metadata
 * and the request header, even when the transport has revoked its adapter. */
static void fmg_windows_queue_failure(void){
 uint64_t qualification;
 if(!firmware_vm.devices.disk->pfn)return;
 /* A secondary CPU may have submitted the failed request while the BSP
  * exited for its timer. Its VMCS does not describe the queue access. */
 if(!firmware_vm.devices.disk->failed && (!fmg_vmcs_selected()||!rd(0x6400,&qualification)||
    qualification!=(((uint64_t)firmware_vm.devices.disk->bar+16)<<16|1)))return;
 uint64_t base=(uint64_t)firmware_vm.devices.disk->pfn<<12;
 uint16_t avail,used,head;
 log_text("FMG.DISK_NOTIFY device_failed=");log_hex(firmware_vm.devices.disk->failed);
 log_text(" backend_failure_line=");log_hex(firmware_vm.devices.disk->backend.failure_line);
 log_text(" adapter_active=");log_hex(firmware_vm.devices.disk_ram.active);
 log_text(" last_index=");log_hex(firmware_vm.devices.disk->backend.index);
 if(!fwm_read_ram(&firmware_vm.memory,base+2050,&avail,2)||!fwm_read_ram(&firmware_vm.memory,base+4098,&used,2))return;
 log_text(" avail=");log_hex(avail);log_text(" used=");log_hex(used);log_text("\n");
 if(avail==used||!fwm_read_ram(&firmware_vm.memory,base+2052+2*(used%128),&head,2))return;
 bool seen[128]={0};
 for(unsigned i=0;head<128&&!seen[head];i++){
  struct {uint64_t addr;uint32_t length;uint16_t flags,next;} desc;
  if(!fwm_read_ram(&firmware_vm.memory,base+16*head,&desc,sizeof desc))return;
  seen[head]=true;
  log_text(" desc=");log_hex(head);log_text(" addr=");log_hex(desc.addr);
  log_text(" length=");log_hex(desc.length);log_text(" flags=");log_hex(desc.flags);
  if(!i&&desc.length==16&&!(desc.flags&2)){
   struct {uint32_t kind,reserved;uint64_t sector;} header;
   if(fwm_read_ram(&firmware_vm.memory,desc.addr,&header,sizeof header)){
    log_text(" kind=");log_hex(header.kind);log_text(" sector=");log_hex(header.sector);
   }
  }
  log_text("\n");
  if(!(desc.flags&1))return;
  head=desc.next;
 }
}
#endif
#ifdef SYLE_KERNEL_DEBUG
static void fmg_debug_vm_field(const char *name,uint32_t encoding){
 uint64_t value;
 log_text(name);
 if(rd(encoding,&value))log_hex(value);
 else log_text("unavailable\n");
}
static bool fmg_debug_read_entry(uint64_t gpa,uint64_t *entry){
 return fwm_read_ram(&firmware_vm.memory,gpa,entry,sizeof *entry);
}
#ifdef SYLE_DEBUG_L1_PF
static struct {
 unsigned id;
 uint64_t address,error;
 const struct lvn_context *cpu;
} pf_stop;
static void fmg_debug_pf_snapshot(void){
 static const char *const names[]={"rax=","rbx=","rcx=","rdx=","rsi=","rdi=","rbp=",
  "r8=","r9=","r10=","r11=","r12=","r13=","r14=","r15="};
 log_text("L1 vCPU=");log_hex(pf_stop.id);
 log_text("fault VA=");log_hex(pf_stop.address);
 log_text("PF error=");log_hex(pf_stop.error);
 fmg_debug_vm_field("L1 RIP=",0x681e);fmg_debug_vm_field("L1 RSP=",0x681c);
 fmg_debug_vm_field("L1 CR3=",0x6802);fmg_debug_vm_field("L1 RFLAGS=",0x6820);
 for(unsigned i=0;i<15;i++){log_text(names[i]);log_hex(pf_stop.cpu->gpr[i]);}
}
static bool debug_pf_exit(unsigned id,struct firmware_vcpu_execution *vcpu,uint64_t address){
 struct lvn_context *cpu=&vcpu->native;
 if(vcpu->debug_pf.busy){vcpu->debug_pf.failed=true;return false;}
 if(vcpu->debug_pf.failed||vcpu->debug_pf.pending||vcpu->gp.pending||vcpu->gp.failed||vcpu->gp.busy)return false;
 uint64_t info,error,vector,event,cs,flags;
 if(!rd(0x4404,&info)||info!=0x80000b0e||!rd(0x4406,&error)||error>UINT32_MAX||
    !rd(0x4408,&vector)||(vector&(1u<<31))||!rd(0x4016,&event)||(event&(1u<<31))||
    !rd(0x0802,&cs)||!rd(0x6820,&flags))return false;
 if(host_debug_pf_armed() && !address && !(cs&3) && !(error&0x16)){
  host_debug_pf_hit();
  pf_stop=(__typeof__(pf_stop)){id,address,error,cpu};
  host_debug_stop("L1 kernel read page fault",fmg_debug_pf_snapshot,fmg_debug_read_entry);
  pf_stop.cpu=0;
 }
 if(!vcpu_debug_pf_stage(&vcpu->debug_pf,flags,(uint32_t)error,0,pic_write))return false;
 cpu->cr2=address;
 return true;
}
#endif
static unsigned fmg_debug_failure_line;
static void fmg_debug_failed_step(void){
 log_text("source line=");log_hex(fmg_debug_failure_line);
 log_text("managed exit reason=");log_hex(fmg_reason);
 if(fmg_vmcs_selected()){
  fmg_debug_vm_field("guest RIP=",0x681e);
  fmg_debug_vm_field("guest CR3=",0x6802);
  fmg_debug_vm_field("exit qualification=",0x6400);
 }
}
#ifdef SYLE_KERNEL_DEBUG_NESTED
static void fmg_debug_trace_cr0(struct nested_l1_context *ctx,bool entering){
 log_text(entering?"KDB.CR0 ENTER cpu=":"KDB.CR0 EXIT cpu=");log_hex(ctx-firmware_vm.nested);
 log_text("previous_or_current_reason=");log_hex(ctx->debug_cr0_exit-1);
 fmg_debug_vm_field("rip=",0x681e);
 fmg_debug_vm_field("rsp=",0x681c);
 fmg_debug_vm_field("cs=",0x0802);
 fmg_debug_vm_field("cr0=",0x6800);
 fmg_debug_vm_field("cr0_mask=",0x6000);
 fmg_debug_vm_field("cr0_shadow=",0x6004);
 fmg_debug_vm_field(entering?"entry_event=":"exit_interruption=",entering?0x4016:0x4404);
 if(!entering){log_text("qualification=");log_hex(ctx->entry.qualification);}
 log_text("rax=");log_hex(ctx->l1_native->gpr[0]);
 log_text("rcx=");log_hex(ctx->l1_native->gpr[2]);
 log_text("rdx=");log_hex(ctx->l1_native->gpr[3]);
}
static void fmg_debug_nested_exit(void){
 const struct nested_l1_context *ctx=firmware_vm.nested_current;
 log_text("L1 vCPU=");log_hex(ctx-firmware_vm.nested);
 log_text("L2 exit reason=");log_hex(ctx->entry.reason);
 log_text("L2 exit qualification=");log_hex(ctx->entry.qualification);
 fmg_debug_vm_field("L2 RIP=",0x681e);
 if(ctx->entry.reason==48)fmg_debug_vm_field("L2 guest physical address=",0x2400);
 if(ctx->entry.reason==31||ctx->entry.reason==32){
  log_text("L2 MSR=");log_hex((uint32_t)ctx->l1_native->gpr[2]);
  fmg_debug_vm_field("L2 CS=",0x0802);
 }
 if(ctx->entry.reason==0)fmg_debug_vm_field("L2 exit interruption=",0x4404);
}
#endif
#endif
static void fmg_dump_failure_log(void){
 if(host_log_failure_checkpoint())return;
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 extern void firmware_save_crash_log(void);
 firmware_save_crash_log();
#endif
}
static int fmg_failed_step(struct firmware_vm *vm,unsigned line){
 extern void log_output_mode(unsigned);
 log_output_mode(0);
 vm->control.failed=true;console_sample_quiet=false;
#ifdef SYLE_NESTED_VMX
 for(unsigned i=0;vm->nested_enabled&&i<FW_CPU_COUNT;i++){
  const struct nested_l1_context *ctx=&vm->nested[i];
  /* Reflection can consume the prepared entry before host-state checks fail. */
  if(!ctx->vmcs.prepared&&!(ctx==vm->nested_current&&ctx->entry.stage&&
     (fmg_reason==20||fmg_reason==24)))continue;
  log_text("NESTED.l1_cpu=");log_hex(i);
  log_text("NESTED.walk=");log_hex(ctx->entry.walk_status);log_text(" fill=");log_hex(ctx->entry.fill_status);
  log_text(" attempt=");log_hex(ctx->entry.attempt);log_text(" vectoring=");log_hex(ctx->entry.vectoring);
  log_text(" exit_rip=");log_hex(ctx->entry.exit_rip);
  log_text("NESTED.stage=");log_hex(ctx->entry.stage);log_text(" field=");log_hex(ctx->entry.field);
  log_text(" en=");log_hex(ctx->entry.en);log_text(" sec=");log_hex(ctx->entry.sec);
  log_text(" event=");log_hex(ctx->entry.event);log_text(" rip=");log_hex(ctx->entry.rip);log_text(" link=");log_hex(ctx->entry.link);
  log_text("NESTED.entry eptp12=");log_hex(ctx->entry.eptp12);
  log_text(" entry_loads=");log_hex(ctx->entry.entry_count);log_text(" exit_loads=");log_hex(ctx->entry.exit_count);
  log_text(" exit_stores=");log_hex(ctx->entry.store_count);log_text(" cr0=");log_hex(ctx->entry.guest_cr0);
  log_text(" cr3=");log_hex(ctx->entry.guest_cr3);log_text(" cr4=");log_hex(ctx->entry.guest_cr4);
  log_text(" entered=");log_hex(ctx->entry.entered);log_text(" exit02=");log_hex(ctx->entry.reason);
  log_text(" qualification=");log_hex(ctx->entry.qualification);log_text(" l2_gpa=");log_hex(ctx->entry.gpa);
  log_text(" instruction_error=");log_hex(ctx->entry.vm_instruction_error);log_text("\n");
 }
 if(vm->nested_enabled){log_text("NESTED.last_field=");log_hex(vm->nested_current->last_field);log_text("\n");}
#endif
#ifdef SYLE_GUEST_SMP
 log_text("FMG.LAPIC svr_writes=");log_hex(firmware_vm.smp.svr_changes);log_text(" svr=");log_hex(vm->bsp.lapic.irq.svr);log_text(" pic=");log_hex(vm->bsp.legacy_pic.active);log_text("\n");
#ifdef SYLE_WINDOWS_GUEST
 if(firmware_ap.last_reason==31||firmware_ap.last_reason==32){
  log_text("FMG.AP_MSR cpu=");log_hex(firmware_vm.selected_ap);
  log_text(" msr=");log_hex((uint32_t)firmware_ap.execution.native.gpr[2]);log_text("\n");
 }
#endif
 log_text("FMG.AP id=");log_hex(firmware_vm.selected_ap);log_text(" entries=");log_hex(firmware_ap.entries);log_text(" init_count=");log_hex(firmware_ap.starts);log_text(" reason=");log_hex(firmware_ap.last_reason);log_text(" rip=");log_hex(firmware_ap.last_rip);log_text(" qual=");log_hex(firmware_ap.last_qual);log_text(" cr0=");log_hex(firmware_ap.execution.mode.cr0);log_text(" cr4=");log_hex(firmware_ap.execution.mode.cr4);log_text(" efer=");log_hex(firmware_ap.execution.mode.efer);log_text(" operand=");log_hex(firmware_ap.last_operand);log_text(" mmio_value=");log_hex(firmware_ap.mmio_value);log_text(" icr=");log_hex(firmware_vm.smp.icr_low);log_text("\n");
#endif
#ifdef SYLE_WINDOWS_GUEST
 if(firmware_vm.devices.disk->failed||fmg_reason==30)fmg_windows_queue_failure();
 log_text("FMG.WINDOWS irq_handoff=");log_hex(firmware_vm.interrupts.active);
 if(fmg_reason==10||fmg_reason==16||fmg_reason==30||fmg_reason==52){
  uint64_t field;
  if(rd(0x0802,&field)){log_text(" cs=");log_hex(field);}
  if(rd(0x4816,&field)){log_text(" cs_ar=");log_hex(field);}
  if(rd(0x0804,&field)){log_text(" ss=");log_hex(field);}
  if(rd(0x4818,&field)){log_text(" ss_ar=");log_hex(field);}
  if(rd(0x4824,&field)){log_text(" interruptibility=");log_hex(field);}
  if(rd(0x6822,&field)){log_text(" pending_debug=");log_hex(field);}
  if(rd(0x681a,&field)){log_text(" dr7=");log_hex(field);}
  if(rd(0x4016,&field)){log_text(" entry_event=");log_hex(field);}
 }
 log_text(" disk_bar=");log_hex(firmware_vm.devices.disk->bar);
 log_text(" disk_command=");log_hex(firmware_vm.devices.disk->command);
 log_text(" disk_status=");log_hex(firmware_vm.devices.disk->status);
 log_text(" disk_pfn=");log_hex(firmware_vm.devices.disk->pfn);
 log_text(" cmos_index=");log_hex(vm->devices.state->rtc.rtc.index);
 log_text(" ioapic_selector=");log_hex(firmware_vm.devices.state->ioapic.io.selector);
 log_text(" firmware_timer_masked=");log_hex(vm->bsp.irq_session.owner.masked);
 log_text(" firmware_timer_pending=");log_hex(vm->bsp.irq_session.owner.pending);
 log_text(" firmware_timer_isr=");log_hex(vm->bsp.irq_session.owner.in_service);
 log_text(" irq_staged=");log_hex(firmware_vm.interrupts.staged);log_text(" irq_accepted=");log_hex(firmware_vm.interrupts.accepted);
 log_text(" lapic_eois=");log_hex(firmware_vm.interrupts.eois);
 log_text(" hpet_irq_enabled=");log_hex(vm->devices.state->hpet.irq.enabled);
 log_text(" rax=");log_hex(vm->bsp.native.gpr[0]);log_text(" rdx=");log_hex(vm->bsp.native.gpr[3]);log_text("\n");
#endif
 log_text("FMG.STEP_FAILED generation=");log_hex(vm->control.generation);log_text(" line=");log_hex(line);
 log_text(" exits=");log_hex(fmg_observed);log_text(" reason=");log_hex(fmg_reason);
 if(fmg_reason==31||fmg_reason==32){log_text(" guest_msr=");log_hex((uint32_t)vm->bsp.native.gpr[2]);
  if(fmg_reason==32){log_text(" guest_value=");log_hex(((uint64_t)(uint32_t)vm->bsp.native.gpr[3]<<32)|(uint32_t)vm->bsp.native.gpr[0]);}}
 if(fmg_vmcs_selected()){uint64_t v=0;rd(0x681e,&v);log_text(" rip=");log_hex(v);rd(0x6400,&v);log_text(" qual=");log_hex(v);if(fmg_reason==48&&rd(0x2400,&v)){log_text(" gpa=");log_hex(v);
#ifdef SYLE_GUEST_SMP
 log_text(" rsi=");log_hex(vm->bsp.native.gpr[4]);
#endif
}}
#ifdef SYLE_WINDOWS_GUEST
 if(fmg_vmcs_selected()){
  uint64_t rip,qual,value;
  if(rd(0x681e,&rip)){
   uint8_t bytes[15];size_t count=io_instruction_fetch(rip,bytes);
   log_text(" instruction_bytes=");log_hex(count);
   for(size_t i=0;i<count&&i<6;i++){log_text(" byte=");log_hex(bytes[i]);}
  }
  if(fmg_reason==28&&rd(0x6400,&qual)&&vcpu_reg_read(firmware_vm.bsp.native.gpr,(qual>>8)&15,&value)){
   log_text(" cr_operand=");log_hex(value);
   if((qual&15)==4){
    log_text(" guest_cr4=");log_hex(firmware_vm.bsp.mode.cr4);
    if(rd(0x6002,&value)){log_text(" cr4_mask=");log_hex(value);}
    if(rd(0x6006,&value)){log_text(" cr4_shadow=");log_hex(value);}
   }
  }
  if(fmg_reason==0&&rd(0x4404,&value)){log_text(" interruption=");log_hex(value);}
  if(rd(0x6800,&value)){log_text(" cr0=");log_hex(value);}
  if(rd(0x6804,&value)){log_text(" cr4=");log_hex(value);}
  if(rd(0x6820,&value)){log_text(" rflags=");log_hex(value);}
 }
#endif
 log_text("\n");
#ifdef SYLE_BOOT_PERF
 if(firmware_vm.devices.disk->failed){
  log_text("FMG.DISK_FAILED stage=");log_text(vm->devices.state->block_work.failure?vm->devices.state->block_work.failure:"transport");
  log_text(" backend_line=");log_hex(firmware_vm.devices.disk->backend.failure_line);
  log_text(" index=");log_hex(firmware_vm.devices.disk->backend.index);
  host_block_report_failure(&firmware_vm.devices.backing);
  log_text("\n");
 }
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
 #ifdef SYLE_GUEST_SMP
 /* Keep the failing AP context at the tail, after the BSP dump, so both
  * the screen and the bounded EFI fallback retain the actual failure. */
 if(firmware_ap.failure_step){
  log_text("FMG.AP_FAILURE_TAIL step=");log_text(firmware_ap.failure_step);
  log_text(" cpu=");log_hex(firmware_vm.selected_ap);
  log_text(" current_exit=");log_hex(firmware_ap.failure_current_exit);
  log_text(" reason=");log_hex(firmware_ap.last_reason);
  log_text(" rip=");log_hex(firmware_ap.last_rip);
  log_text(" qual=");log_hex(firmware_ap.last_qual);
  log_text(" rax=");log_hex(firmware_ap.execution.native.gpr[0]);
  log_text(" rcx=");log_hex(firmware_ap.execution.native.gpr[2]);
  log_text(" rdx=");log_hex(firmware_ap.execution.native.gpr[3]);log_text("\n");
 }
 #endif
 #ifdef SYLE_WINDOWS_GUEST
 pci_pt_failure_tail();
 #endif
 fmg_dump_failure_log();
#endif
#ifdef SYLE_KERNEL_DEBUG
 fmg_debug_failure_line=line;
 host_debug_stop("managed VM step failed",fmg_debug_failed_step,fmg_debug_read_entry);
#endif
 return 1;
}
static uint64_t fmg_hash(uint64_t h,const void*p,size_t n){return syle_managed_hash(h,p,n);}
static bool fmg_rt_vmread(void *x,uint32_t field,uint64_t *value){(void)x;return rd(field,value);}
/* A diagnostic integrity digest, not a cryptographic security claim. Includes
 * all owned guest RAM, exact current VMCS fields, GPRs and saved guest FX/MSRs.
 * No sampling, dispatch, clock advancement or event mutation occurs here. */
static bool fmg_snapshot(struct firmware_vm *vm,uint64_t*out){
 if(!out||!host_pool.bsp.host.ready||!host_pool.bsp.host.cpu.active||!vm->memory.prepared||!safe()||lvn_armed_rip||
 (vm->bsp.legacy_pic.active&&vm->bsp.legacy_pic.runtime.inflight)||vm->bsp.irq_session.active_attempt)return false;
 uint64_t current=UINT64_MAX;unsigned char bad;
 __asm__ volatile("vmptrst %1;setna %0":"=qm"(bad),"=m"(current)::"cc","memory");
 if(bad||current!=host_pool.bsp.host.vmcs.page)return false;
 uint64_t h=UINT64_C(1469598103934665603);
 h=fmg_hash(h,&current,sizeof current);h=fmg_hash(h,&vm->memory.eptp,sizeof vm->memory.eptp);
 const uint32_t fields[]={0x681e,0x681c,0x6820,0x6800,0x6802,0x6804,0x2806,0x680e,0x6810,0x0802,0x0804,0x4816,0x4818,0x4016,0x4018,0x401a,0x4824,0x4826,0x4002,0x401e,0x201a};
 if(!syle_managed_hash_vmcs_fields(h,fields,sizeof fields/sizeof*fields,0,fmg_rt_vmread,&h))return false;
 h=fmg_hash(h,vm->bsp.native.gpr,sizeof vm->bsp.native.gpr);h=fmg_hash(h,&vm->bsp.native.resume,sizeof vm->bsp.native.resume);h=fmg_hash(h,&vm->bsp.state.guest,sizeof vm->bsp.state.guest);
 for(unsigned p=0;p<FWM_RAM_PAGES;p++){
  if(!fwm_owned_page(&vm->memory,vm->memory.ram[p]))return false;
  const void*v=vm->memory.owner.map(vm->memory.owner.context,vm->memory.ram[p]);if(!v)return false;
  h=fmg_hash(h,v,4096);
 }
 for(unsigned p=0;p<vm->memory.flash_pages;p++){
  if(!fwm_owned_page(&vm->memory,vm->memory.flash[p]))return false;
  const void*v=vm->memory.owner.map(vm->memory.owner.context,vm->memory.flash[p]);if(!v)return false;h=fmg_hash(h,v,4096);
 }
 for(unsigned p=0;p<FWM_TABLE_PAGES;p++)if(vm->memory.tables[p]){
  if(!fwm_owned_page(&vm->memory,vm->memory.tables[p]))return false;
  const void*v=vm->memory.owner.map(vm->memory.owner.context,vm->memory.tables[p]);if(!v)return false;h=fmg_hash(h,v,4096);
 }
#define HASH(x) h=fmg_hash(h,&x,sizeof x)
#ifdef SYLE_WINDOWS_GUEST
 uint64_t pat;if(!rd(0x2804,&pat))return false;
 HASH(vm->bsp.native_paging);HASH(vm->bsp.tpr);HASH(vm->devices.state->ioapic);HASH(vm->devices.state->ps2);HASH(pat);HASH(vm->memory.win_msrs);HASH(vm->interrupts);HASH(vm->bsp.native.guest_dr6);
#endif
#ifdef SYLE_NESTED_VMX
 HASH(vm->nested_enabled);
 if(vm->nested_enabled)for(unsigned i=0;i<FW_CPU_COUNT;i++){
  HASH(vm->nested[i].vmcs);HASH(vm->nested[i].parked_vmcs);HASH(vm->nested[i].entry);HASH(vm->nested[i].cache);
#if NESTED_L1_CPUS > 2
  HASH(vm->nested[i].pause_backoff);
#endif
 }
#endif
#ifdef SYLE_GUEST_SMP
 HASH(vm->smp);HASH(vm->aps);
#ifdef SYLE_RUNTIME_SMP
 HASH(vm->bsp_halted);
#endif
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  vm->selected_ap=id;
  bool ap_ok=(vm->aps[vm->selected_ap-1]).page&&FW_SWITCH(host_pool.bsp.host.vmcs.page,(vm->aps[vm->selected_ap-1]).page);
  if(ap_ok){
   for(unsigned i=0;i<host_pool.bsp.host.plan.count;i++){
    uint64_t value;
    if(!rd(host_pool.bsp.host.plan.fields[i].encoding,&value)){ap_ok=false;break;}
    h=fmg_hash(h,&value,sizeof value);
   }
   if(!FW_SWITCH((vm->aps[vm->selected_ap-1]).page,host_pool.bsp.host.vmcs.page))fatal();
  }
  vm->selected_ap=1;
  if(!ap_ok)return false;
 }
#endif
#if defined(SYLE_GUEST_SMP) || defined(SYLE_WINDOWS_GUEST)
 HASH(vm->devices.state->hpet);HASH(vm->devices.state->hpet_delivery);HASH(vm->devices.state->hpet_access);
#endif
 HASH(vm->rom);HASH(vm->bsp.apic_accessed);HASH(vm->bsp.apic_svr_dirty);HASH(vm->bsp.tpm_absent);HASH(vm->bsp.cache);HASH(vm->bsp.cache_attempted);
 HASH(vm->devices.state->disk_access);HASH(vm->devices.state->block_work);HASH(vm->platform_control);HASH(vm->devices.state->console);HASH(vm->devices.state->post);HASH(vm->bsp.microcode);
 HASH(vm->paging_policy);HASH(vm->startup_paging_policy);
 HASH(vm->bsp.mode);HASH(vm->bsp.lapic);HASH(vm->bsp.event_commit);HASH(vm->bsp.irq_session);HASH(vm->bsp.irq_window);HASH(vm->bsp.halt);HASH(vm->bsp.pause);HASH(vm->bsp.firmware_apic);HASH(vm->tsc);HASH(vm->devices.state->pci);HASH(vm->devices.state->rtc);HASH(vm->devices.state->firmware_config);HASH(vm->bsp.debug_read);HASH(*firmware_vm.devices.disk);HASH(vm->devices.state->legacy);HASH(vm->devices.state->legacy_ready);HASH(vm->bsp.legacy_pic);HASH(vm->bsp.gp);HASH(vm->bsp.gp_history);HASH(vm->bsp.debug_pf);HASH(vm->devices.state->pit2);HASH(vm->devices.state->pit2_ready);HASH(vm->bsp.debug);
#undef HASH
 *out=h;return true;
}
/* Legal only after all VMCS/EPT users detach, store close and complete RAM
 * release (or the explicit warm-reset path). Instance VMXON remains live.
 * This is fresh-domain initialization, never a reset of live IRQ/VMCS owners. */
static void fmg_fresh_domain(struct firmware_vm *vm){
#define ZERO(x) x=(__typeof__(x)){0}
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_FIRMWARE_PERSISTENT)
 ZERO(pci_pt_failure);
#endif
#if defined(SYLE_GUEST_SMP) || defined(SYLE_WINDOWS_GUEST)
 ZERO(vm->devices.state->hpet_delivery);
 ZERO(vm->devices.state->hpet_access);
 hpet_init(&vm->devices.state->hpet,
#ifdef SYLE_WINDOWS_GUEST
 true
#else
 false
#endif
 );
#ifdef SYLE_WINDOWS_GUEST
#ifdef SYLE_WINDOWS_EXIT_PROFILE
#ifdef SYLE_HOST_PARALLEL
#ifdef SYLE_TRACE_WINDOWS_IPI
 ZERO(win_ipi_profile);win_post_receipt_group=false;
 for(unsigned id=0;id<FW_CPU_CAPACITY;id++)
  for(unsigned v=0;v<256;v++)win_pending_ipi[id][v]=0;
#endif
 win_bitmap_ready=false;win_slice=0;
 for(unsigned i=0;i<FW_CPU_CAPACITY;i++)ZERO(win_round[i]);
 for(unsigned i=0;i<=FMP_RUN;i++)ZERO(win_wait[i]);
#endif
 ZERO(win_bsp_tsc);ZERO(win_exit_profile[0]);ZERO(win_exit_profile[1]);
#endif
 win_ps2_reset();win_irq_reset();win_user_cpuid_seen=win_user_pause_seen=win_step_read_seen=false;
#endif
#endif
#ifdef SYLE_TRACE_L1_LATENCY
 for(unsigned id=0;id<FW_CPU_COUNT;id++)ZERO(l1_latency[id]);
#endif
#ifdef SYLE_NESTED_VMX
 ZERO(vm->nested_current->irq0_cost);
#endif
#ifdef SYLE_TRACE_L2_CLOCK
 nested_clock_count=0;
 ZERO(nested_timer_counters[0]);ZERO(nested_timer_counters[1]);
#endif
 ZERO(vm->bsp.debug_read);ZERO(vm->bsp.irq_session);ZERO(vm->bsp.irq_route);ZERO(vm->bsp.irq_window);ZERO(vm->bsp.pause);ZERO(vm->bsp.halt);halt_supported=false;vm->bsp.halt_eois=vm->bsp.halt_last_eoi_wake=0;
 vm->trace_quiet=false;
 ZERO(vm->rom);
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(!win_warm_restart)
#endif
 {ZERO(vm->memory);}
 ZERO(vm->bsp);ZERO(cpu);ZERO(vm->devices.state->pci);ZERO(vm->devices.state->rtc);ZERO(vm->devices.state->rtc_access);ZERO(vm->devices.state->firmware_config);ZERO(vm->devices.state->pic);ZERO(vm->bsp.firmware_apic);ZERO(clock_source);ZERO(vm->tsc);
 ZERO(observation_trace);observation_deferred=observation_finished=console_sample_quiet=false;
#if defined(SYLE_FIRMWARE_CONSOLE_PROBE) || defined(SYLE_FIRMWARE_DISK_PROBE)
 console_count=0;
#endif
 ZERO(vm->devices.state->console);ZERO(*firmware_vm.devices.disk);ZERO(firmware_vm.devices.disk_ram);ZERO(vm->bsp.microcode);ZERO(vm->devices.state->pit2);vm->devices.state->pit2_ready=false;ZERO(vm->bsp.debug);ZERO(vm->devices.state->legacy);ZERO(vm->bsp.legacy_pic.runtime);vm->devices.state->legacy_ready=vm->bsp.legacy_pic.active=vm->bsp.legacy_pic.window=false;vm->bsp.legacy_pic.irq5_receipts=0;
 ZERO(vm->devices.state->post);ZERO(vm->bsp.gp);ZERO(vm->bsp.gp_history);
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(!win_warm_restart)
#endif
 {ZERO(firmware_vm.devices.backing.store);}
 ZERO(vm->platform_control);ZERO(vm->devices.state->block_work);ZERO(vm->devices.state->disk_access);
 fmg_observed=fmg_reason=0;fmg_io_failed=false;
 firmware_control_reset_io(&vm->control);
#undef ZERO
}
/* These checks consume the existing native teardown state. The C++ owner
 * never interprets a destructor, a timeout or a software pause as proof that
 * VMCS/EPT/DMA users detached. Caller holds fmg_enter's stopped-owner cut. */
/* Executed on the controller with interrupts/entry submission excluded.
 * A selected AP may have exited; selection alone does not mean it is running. */
static bool fmg_memory_quiescent(void *context,const struct firmware_memory *memory){
 struct firmware_vm *vm=context;
 if(vm!=&firmware_vm||memory!=&vm->memory||lvn_armed_rip||vm->bsp.state.host_dirty)return false;
#ifdef SYLE_HOST_PARALLEL
 if(host_pool.bsp_id!=fmp_lapic_id())return false;
 for(unsigned i=0;i<FMP_HOST_CPUS-1;i++)
  if(!fmp_idle(&host_pool.aps[i])||fmp_faulted(&host_pool.aps[i]))return false;
#else
 if(!FW_QUIESCENT())return false;
#endif
#ifdef SYLE_GUEST_SMP
 for(unsigned id=1;id<FW_CPU_COUNT;id++)if(vm->aps[id-1].execution.state.host_dirty)return false;
#endif
 return true;
}
static bool fmg_memory_invalidate(void *context,const struct firmware_memory *memory,uint64_t root){
 if(!fmg_memory_quiescent(context,memory)||root!=memory->eptp)return false;
#ifdef SYLE_HOST_PARALLEL
 return fmp_shared_invept();
#else
 return !host_pool.bsp.host.cpu.active||host_pool.bsp.ops.invept(host_pool.bsp.ops.context,root);
#endif
}
static bool fmg_memory_detached(void *context,const struct firmware_memory *memory){
 struct firmware_vm *vm=context;
 if(vm!=&firmware_vm||memory!=&vm->memory||vm->bsp.state.host_dirty||
    vm->devices.disk_ram.active||vm->devices.backing.pending||
    vm->devices.backing.servicing||(vm->devices.state&&vm->devices.state->block_work.active)||
    host_pool.bsp.host.quarantined||host_pool.bsp.host.ready||host_pool.bsp.host.vmcs.page)return false;
 if(host_pool.bsp.host.cpu.active&&host_pool.bsp.host.vmcs.eptp&&!host_pool.bsp.host.vmcs.detached)return false;
#ifdef SYLE_HOST_PARALLEL
 if(!FW_QUIESCENT())return false;
 for(unsigned id=1;id<FMP_HOST_CPUS;id++){
  const struct lvh_context *host=&host_pool.aps[id-1].session.host;
  if(host->quarantined||host->ready||host->vmcs.page||
     (host->cpu.active&&host->vmcs.eptp&&!host->vmcs.detached))return false;
 }
#endif
#ifdef SYLE_GUEST_SMP
 for(unsigned id=1;id<FW_CPU_COUNT;id++)if(vm->aps[id-1].page||vm->aps[id-1].execution.state.host_dirty)return false;
#endif
#ifdef SYLE_NESTED_VMX
 if(vm->nested_enabled)for(unsigned id=0;id<FW_CPU_COUNT;id++){
  const struct nested_l1_context *nested=&vm->nested[id];
  if(nested->cpu.page||nested->composed.root||nested->composed_budget.pages)return false;
#ifdef SYLE_WINDOWS_GUEST
  if(nested->win_ept.root_hpa||nested->win_ept.pages)return false;
#endif
 }
#endif
 return true;
}
static bool fmg_memory_can_release(void *context,const struct firmware_memory *memory){
 struct firmware_vm *vm=context;
 if(!fmg_memory_detached(context,memory))return false;
 if(vm->devices.backing.store.sectors)return false;
#ifdef SYLE_FIRMWARE_PERSISTENT
 if(pci_pt_active()||host_dma_active())return false;
#endif
 return true;
}
static bool fmg_memory_can_retain(void *context,const struct firmware_memory *memory){
 if(!fmg_memory_detached(context,memory))return false;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
#ifdef SYLE_FIRMWARE_PERSISTENT
 /* The warm profile retains the IOMMU domain. Recheck real device quiescence
  * before clearing RAM; an active mapping alone is never a stop receipt. */
 if(!pci_pt_quiesce_restart())return false;
#endif
 return true;
#else
 return false;
#endif
}
static bool fmg_clock_sample_ns(void *ctx,uint64_t *out){
 return syle_managed_clock_sample_ns((const struct lhcr_source *)ctx,out);
}
static int fmg_prepare(void*ctx,uint64_t profile){
 if(ctx!=&firmware_vm)return 1;
 struct firmware_vm *vm=ctx;
 struct host_context saved=fmg_enter();int result=1;
 if(vm->control.owned||vm->control.generation==UINT64_MAX||
    vm->devices.backing.pending||vm->devices.backing.servicing||(vm->devices.state&&vm->devices.state->block_work.active))goto done;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
 vm->vcpu_count=host_pool.count;
#endif
#ifdef SYLE_RUNTIME_SMP
 uint64_t requested=profile>>SYLE_GUEST_CREATE_VCPU_SHIFT;
 profile&=SYLE_GUEST_CREATE_PROFILE_MASK;
 if(!requested)requested=SYLE_GUEST_VCPU_COUNT;
 if(requested>FW_CPU_CAPACITY)goto done;
#ifdef SYLE_NESTED_VMX
 if(profile==SYLE_GUEST_NESTED_BOOT_PROFILE&&requested>NESTED_L1_CPUS)goto done;
#endif
#endif
#ifdef SYLE_NESTED_VMX
 if(profile!=SYLE_GUEST_BOOT_PROFILE&&profile!=SYLE_GUEST_NESTED_BOOT_PROFILE)goto done;
 vm->nested_enabled=profile==SYLE_GUEST_NESTED_BOOT_PROFILE;
#else
 if(profile!=SYLE_GUEST_BOOT_PROFILE)goto done;
#endif
#ifdef SYLE_RUNTIME_SMP
 vm->vcpu_count=(unsigned)requested;
 vm->bsp_halted=vm->reported_halt=false;
#endif
 if(!host_pool.resources.resources_ready)goto done;
 const struct fwm_cpp_lifecycle_ops memory_lifecycle={vm,fmg_memory_can_release,fmg_memory_can_retain,fmg_memory_quiescent,fmg_memory_invalidate};
 bool retain_memory=false;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
 retain_memory=win_warm_restart;
#endif
 if(!fwm_cpp_bind(&vm->memory,&memory_lifecycle)||!fwm_cpp_can_reset(&vm->memory,retain_memory))goto done;
 firmware_vm_bind_devices(vm,syle_vm_create_devices());
 if(!vm->devices.state)goto done;
 fmg_fresh_domain(vm);
#ifdef SYLE_FIRMWARE_GRAPHICS
 firmware_display_reset();
#endif
 vm->control.owned=true;vm->control.failed=false;vm->control.paused=false;vm->control.running=false;
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(!win_warm_restart)
#endif
 vm->control.baseline_pages=pmm_get_stats().allocated_pages;
 vm->control.generation++;
#ifdef SYLE_BOOT_PERF
 perf_begin();
#endif
 if(!fmg_uefi_configure_machine(vm)||!fmg_prepare_runtime(vm)){
  vm->control.failed=true;log_text("FMG.CREATE_FAILED stage=");log_hex(host_pool.bsp.host.open_stage);log_text("\n");
  fmg_dump_failure_log();goto done;
 }
#ifdef SYLE_GUEST_SMP
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  log_text("FMG.AP parked vmcs=");log_hex(vm->aps[id-1].page);
  log_text(" ept=");log_hex(vm->memory.eptp);log_text(" cpu=");log_hex(id);log_text("\n");
 }
#endif
 {
  if(clock_source.sample&&!syle_vm_bind_clock(&clock_source,fmg_clock_sample_ns)){
   vm->control.failed=true;goto done;
  }
  vm->vm_handle=syle_vm_active_handle();
  if(!fmg_bind_dispatch(vm)){vm->control.failed=true;goto done;}
 }
 vm->control.prepared=true;result=0;
 log_text("FMG.CREATE generation=");log_hex(vm->control.generation);log_text(" vmcs=");log_hex(host_pool.bsp.host.vmcs.page);log_text(" ept=");log_hex(vm->memory.eptp);log_text(" allocated_delta=");log_hex(pmm_get_stats().allocated_pages-vm->control.baseline_pages);log_text("\n");
 host_log_checkpoint();
 done:fmg_leave(&saved);return result;
}
static int fmg_release(void *ctx);
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
static bool menu_mouse_down;
int firmware_power_menu_key(void){
 uint8_t status=win_ps2_in(0x64);
 if(status!=0xff&&(status&1)){
  uint8_t code=win_ps2_in(0x60);
  if(!(status&0xe0)&&(code==0x1c||code==0x02))return '1';
 }
 if(!host_pointer_present())return -1;
 /* Host pointer polling requires the kernel address space. */
 struct host_context saved=fmg_enter();
 struct host_pointer_sample report;
 bool received=host_pointer_read(&report);
 fmg_leave(&saved);
 if(received){
  bool down=(report.buttons&1)!=0,pressed=down&&!menu_mouse_down;
  menu_mouse_down=down;
  if(pressed)return '1';
 }
 return -1;
}
#endif
static bool fmg_uefi_quiesce_all(void *ctx){
 struct firmware_vm *vm=ctx;
 if(!vm)return false;
#ifdef SYLE_NESTED_VMX
 nested_drop_all(true);
#endif
#ifdef SYLE_FIRMWARE_GRAPHICS
 if(vm->devices.state&&!firmware_display_present(&vm->memory,&vm->devices.state->firmware_config.graphics,
                                                 vm->bsp.firmware_apic.reference,true))return false;
#endif
 return true;
}
static bool fmg_uefi_flush_storage(void *ctx){
 struct firmware_vm *vm=ctx;
 const struct vrw_store *store=&vm->devices.backing.store;
 return store->flush&&store->flush(store->ctx);
}
static bool fmg_uefi_release_all(void *ctx){
 struct firmware_vm *vm=ctx;
 if(!vm)return false;
 if(vm->devices.state){
  if(!syle_vm_unbind_devices())return false;
  firmware_vm_bind_devices(vm,0);
 }
 return true;
}
static bool fmg_uefi_configure_machine(struct firmware_vm *vm){
 const struct syle_uefi_machine_config cfg={
#ifdef SYLE_WINDOWS_GUEST
  .profile={.acpi_profile=SYLE_ACPI_PROFILE_FULL_PC},
#else
  .profile={.acpi_profile=SYLE_ACPI_PROFILE_MINIMAL},
#endif
  /* Match the previous fw_cfg count: UP is 1, SMP follows the active profile. */
#ifdef SYLE_GUEST_SMP
  .vcpu_count=FW_CPU_COUNT,
#else
  .vcpu_count=1u,
#endif
  .generation=vm->control.generation,
#ifdef SYLE_NESTED_VMX
  .nested_enabled=vm->nested_enabled,
#endif
#ifdef SYLE_PCI_PASSTHROUGH
  .passthrough_enabled=true,
#endif
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
  .allow_warm_reset=true,
#endif
  .storage_backend=SYLE_STORAGE_LEGACY_VIRTIO,
 };
 return syle_uefi_machine_configure(&cfg,vm,fmg_uefi_quiesce_all,
                                        fmg_uefi_flush_storage,fmg_uefi_release_all);
}
static int fmg_run_vm(struct firmware_vm *vm,bool resuming){
 if(!syle_uefi_machine_is_configured()){
  if(resuming||vm->control.running||!fmg_uefi_configure_machine(vm))return fmg_failed_step(vm,__LINE__);
 }
 if(syle_uefi_machine_is_faulted())return fmg_failed_step(vm,__LINE__);
 struct vm_run_result result;
 return syle_vm_run(vm,&result)?0:fmg_failed_step(vm,__LINE__);
}
static int fmg_start(void*ctx){
 if(ctx!=&firmware_vm)return 1;
 struct firmware_vm *vm=ctx;
 struct host_context saved=fmg_enter();int result=1;
 if(!vm->control.prepared||vm->control.failed||!safe())goto done;
 if(!fwm_cpp_synchronize(&vm->memory)||!fwm_cpp_can_enter(&vm->memory))goto done;
 bool resuming=vm->control.paused;
 uint64_t resume_hash=0;
 if(resuming){
  if(fmg_observed!=vm->control.entries_at_stop||!fmg_snapshot(vm,&resume_hash)||resume_hash!=vm->control.stop_hash||
     !syle_uefi_machine_is_configured()||syle_uefi_machine_is_faulted()){fmg_failed_step(vm,__LINE__);goto done;}
 }
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 /* Only an explicit START can enter here again after S5. */
#ifdef SYLE_BOOT_PERF
 static bool closing_s5,logging_poweroff,resume_pending_s5;
 static uint64_t s5_gen,resume_pending_hash;
 if(s5_gen!=vm->control.generation){closing_s5=false;logging_poweroff=false;resume_pending_s5=false;s5_gen=vm->control.generation;}
 bool power_on=vm->devices.state->pci.pm.poweroff&&!closing_s5;
#else
 bool power_on=vm->devices.state->pci.pm.poweroff;
#endif
 result=vm->devices.state->pci.pm.poweroff?0:fmg_run_vm(vm,resuming);
 if(!result&&!power_on&&vm->devices.state->pci.pm.poweroff){
#ifdef SYLE_BOOT_PERF
  if(firmware_vm.devices.backing.usb){
   if(!closing_s5){
    log_text("FMG.S5_RECEIVED generation=");log_hex(vm->control.generation);
    closing_s5=true;
    vm->devices.state->block_work.checkpoint_pending=true;
    vm->devices.state->block_work.shutdown_barrier=true;
   }
   if(!persistent_service(vm)){resume_pending_s5=false;result=fmg_failed_step(vm,__LINE__);goto done;}
   if(persistent_busy(vm)){
    if(resuming){resume_pending_s5=true;resume_pending_hash=resume_hash;vm->control.paused=false;}
    vm->control.running=true;goto done;
   }
  }else
#endif
  {
   log_text("FMG.S5_RECEIVED generation=");log_hex(vm->control.generation);
   if(!firmware_vm.devices.backing.store.flush(firmware_vm.devices.backing.store.ctx)){result=fmg_failed_step(vm,__LINE__);goto done;}
   log_text("FMG.S5_DISK_FLUSHED\n");
  }
#ifdef SYLE_BOOT_PERF
  if(!logging_poweroff)
#endif
  {
   if(!pci_pt_quiesce_restart()){
#ifdef SYLE_BOOT_PERF
    resume_pending_s5=false;
#endif
    result=fmg_failed_step(vm,__LINE__);goto done;}
   firmware_display_revoke();
   extern void log_output_mode(unsigned);
   log_output_mode(0);
#ifdef SYLE_BOOT_PERF
   perf_usb_commands();
#endif
   log_text("FMG.POWER_OFF generation=");log_hex(vm->control.generation);log_text("\n");
#ifdef SYLE_BOOT_PERF
   if(firmware_vm.devices.backing.usb){
    if(resuming){resume_pending_s5=true;resume_pending_hash=resume_hash;vm->control.paused=false;}
    vm->devices.state->block_work.checkpoint_pending=true;logging_poweroff=true;vm->control.running=true;goto done;
   }
#endif
  }
#ifdef SYLE_BOOT_PERF
  closing_s5=false;logging_poweroff=false;
#endif
  vm->control.running=false;
  menu_mouse_down=(firmware_vm.devices.state->ps2.buttons&1)!=0;
  /* Enable the translated keyboard in polling mode, with IRQs masked. */
  if(win_ps2_in(0x64)!=0xff){
   if(!win_ps2_out(0x64,0x60)||!win_ps2_out(0x60,0x64)){
#ifdef SYLE_BOOT_PERF
    resume_pending_s5=false;
#endif
    result=fmg_failed_step(vm,__LINE__);goto done;}
   for(unsigned i=0;i<64&&(win_ps2_in(0x64)&1);i++)(void)win_ps2_in(0x60);
   if(!win_ps2_out(0x60,0xf4)){
#ifdef SYLE_BOOT_PERF
    resume_pending_s5=false;
#endif
    result=fmg_failed_step(vm,__LINE__);goto done;}
  }
#ifdef SYLE_BOOT_PERF
  if(resuming||resume_pending_s5){
   const uint64_t final_hash=resuming?resume_hash:resume_pending_hash;
   log_text("FMG.RESUME same_guest=1 generation=");log_hex(vm->control.generation);log_text(" entries_unchanged=");log_hex(vm->control.entries_at_stop);log_text(" state_hash=");log_hex(final_hash);log_text("\n");
   resume_pending_s5=false;vm->control.paused=false;
  }
#else
  if(resuming){
   log_text("FMG.RESUME same_guest=1 generation=");log_hex(vm->control.generation);log_text(" entries_unchanged=");log_hex(vm->control.entries_at_stop);log_text(" state_hash=");log_hex(resume_hash);log_text("\n");
   vm->control.paused=false;
  }
#endif
  result=SYLE_GUEST_POWERED_OFF;goto done;
 }
#else
 result=fmg_run_vm(vm,resuming);
#endif
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(!result && (vm->platform_control.reboot||power_on)){
  if(!pci_pt_quiesce_restart()){result=fmg_failed_step(vm,__LINE__);goto done;}
#ifdef SYLE_BOOT_PERF
  perf_usb_commands();
#endif
  log_text(power_on?"FMG.POWER_ON previous_generation=":"FMG.RESTART requested generation=");log_hex(vm->control.generation);
  if(!power_on&&win_restart_host){
   log_text(" target=host\n");host_log_checkpoint();
   __asm__ volatile("outb %0,%1"::"a"((uint8_t)6),"Nd"((uint16_t)0xcf9):"memory");
   for(;;)__asm__ volatile("cli;hlt");
  }
  log_text(" target=guest\n");
  uint64_t profile=SYLE_GUEST_BOOT_PROFILE;
#ifdef SYLE_NESTED_VMX
  if(vm->nested_enabled)profile=SYLE_GUEST_NESTED_BOOT_PROFILE;
#endif
  fmg_leave(&saved);
  win_warm_restart=true;
  result=fmg_release(ctx)||fmg_prepare(ctx,profile);
  win_warm_restart=false;
  return result;
 }
#endif
#ifdef SYLE_RUNTIME_SMP
 if(!result&&vm->bsp_halted&&!vm->reported_halt){
  unsigned halted=1;
  for(unsigned i=0;i+1<FW_CPU_COUNT;i++){
   const struct firmware_ap_cpu *ap=&vm->aps[i];
   if(ap->starts&&ap->last_reason==12&&!ap->initialized&&!ap->runnable&&!ap->halt_if)halted++;
  }
  if(halted==FW_CPU_COUNT){
   vm->reported_halt=true;
   log_text("FMG.L1_HALTED cpus=");log_hex(halted);log_text("\n");
  }
 }
#endif
#ifdef SYLE_FIRMWARE_GRAPHICS
 if(!result&&!firmware_display_present(&vm->memory,&vm->devices.state->firmware_config.graphics,vm->bsp.firmware_apic.reference,false))result=fmg_failed_step(vm,__LINE__);
#endif
#ifdef SYLE_BOOT_PERF
 if(!result)perf_poll();
#endif
 if(!result&&resuming){
  log_text("FMG.RESUME same_guest=1 generation=");log_hex(vm->control.generation);log_text(" entries_unchanged=");log_hex(vm->control.entries_at_stop);log_text(" state_hash=");log_hex(resume_hash);log_text("\n");
  vm->control.paused=false;
 }
 vm->control.running=result==0;
 done:if(vm->bsp.state.host_dirty||(host_pool.bsp.control.vmxe_changed&&!safe()))fatal();fmg_leave(&saved);return result;
}
static int fmg_stop(void*ctx){
 if(ctx!=&firmware_vm)return 1;
 struct firmware_vm *vm=ctx;
 struct host_context saved=fmg_enter();int result=0;
 if(vm->bsp.state.host_dirty||(host_pool.bsp.control.vmxe_changed&&!safe()))fatal();
 if(vm->control.prepared&&!vm->control.failed&&!vm->control.paused){
#ifdef SYLE_BOOT_PERF
  if(!persistent_drain(vm)){result=1;vm->control.failed=true;goto done;}
#endif
  const bool quiesced=vm->control.running?syle_uefi_machine_quiesce():fmg_uefi_quiesce_all(vm);
  if(!quiesced||!(vm->control.running?syle_uefi_machine_flush_storage():fmg_uefi_flush_storage(vm))||
     !fmg_snapshot(vm,&vm->control.stop_hash)){result=1;vm->control.failed=true;goto done;}
  vm->control.entries_at_stop=fmg_observed;vm->control.paused=true;
  vm->control.running=false;
  log_text("FMG.STOP generation=");log_hex(vm->control.generation);log_text(" entries=");log_hex(fmg_observed);log_text(" state_hash=");log_hex(vm->control.stop_hash);log_text(" running=0 retained=1\n");
 }else if(vm->control.running){
  if(!syle_uefi_machine_quiesce()){result=1;vm->control.failed=true;goto done;}
  vm->control.running=false;
 }
 done:fmg_leave(&saved);return result;
}
static int fmg_release(void*ctx){
 if(ctx!=&firmware_vm)return 1;
 struct firmware_vm *vm=ctx;
 struct host_context saved=fmg_enter();int result=1;
 if(vm->bsp.state.host_dirty||(host_pool.bsp.control.vmxe_changed&&!safe()))fatal();
 if(!vm->control.owned){
  struct fwm_cpp_info memory_info;
  if(!fwm_cpp_query(&vm->memory,&memory_info)||fwm_cpp_can_reset(&vm->memory,false)){result=0;goto done;}
  /* A retained bank survives the warm release/prepare gap. If prepare is
   * rejected before setting owned (for example, exhausted generation), the
   * next release must still close that bank and its device dependencies. */
  vm->control.owned=true;vm->control.failed=true;
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
  win_warm_restart=false;
#endif
 }
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(win_warm_restart){
  struct fwm_cpp_info memory_info;
  if(!fwm_cpp_query(&vm->memory,&memory_info))goto done;
  /* A partially applied warm reset is not another retained restart. Close
   * the retained devices/DMA domain before retrying backing reclamation. */
  if(memory_info.phase==fwm_cpp_failed||memory_info.phase==fwm_cpp_closing||
     memory_info.phase==fwm_cpp_quarantined)win_warm_restart=false;
 }
#endif
#ifdef SYLE_BOOT_PERF
 if(!persistent_drain(vm))goto done;
#endif
 if(vm->devices.backing.pending||vm->devices.backing.servicing||
    (vm->devices.state&&vm->devices.state->block_work.active))goto done;
 /* All operations are synchronous; no vCPU or producer is in flight. Disk
  * close failures retain ownership before any backing RAM can be released. */
#ifdef SYLE_FIRMWARE_PERSISTENT
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(!win_warm_restart)
#endif
 if((pci_pt_active()||host_dma_active())&&!pci_pt_shutdown())goto done;
#endif
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(!win_warm_restart)
#endif
 if(vm->devices.backing.store.sectors&&!persistent_store_close(vm))goto done;
#ifdef SYLE_RUNTIME_SMP
 log_text("FMG.SMP_CLOCK scaled_ap_slots=");log_hex(vm->smp.scaled_ap_slots);
 log_text(" idle_bsp_skips=");log_hex(vm->smp.idle_bsp_skips);log_text("\n");
#endif
#ifdef SYLE_TRACE_L1_LATENCY
 for(unsigned id=0;id<FW_CPU_COUNT;id++){
  const struct l1_latency *t=&l1_latency[id];
  if(!t->end)continue;
  log_text("L1.LAT cpu=");log_hex(id);log_text(" span=");log_hex(t->end-t->begin);
  log_text(" ready_wait=");log_hex(t->wait);log_text(" ready_max=");log_hex(t->wait_max);
  log_text(" slots=");log_hex(t->slots);log_text(" pauses=");log_hex(t->pauses);
  log_text(" poll_max=");log_hex(t->poll_delay_max);log_text(" inject_max=");log_hex(t->inject_delay_max);
  log_text(" irqs=");log_hex(t->irqs);log_text(" irq_tail=");log_hex(t->last_irq?t->end-t->last_irq:0);
  log_text(" periodic=");log_hex(t->timer_periodic);log_text(" oneshot=");log_hex(t->timer_oneshot);
  log_text(" blocked_age=");log_hex(t->blocked_age);log_text(" blocked_gate=");log_hex(t->blocked_gate);
  log_text(" blocked_rip=");log_hex(t->blocked_rip);log_text(" blocked_exit=");log_hex(t->blocked_exit);
  log_text(" blocked_mmio=");log_hex(t->blocked_operand);
  log_text("\n");
 }
#endif
#ifdef SYLE_NESTED_VMX
 nested_drop_all(false);
#endif
#ifdef SYLE_GUEST_SMP
#ifdef SYLE_HOST_PARALLEL
 if(!fmp_release_vcpus())goto done;
 for(unsigned id=1;id<FMP_HOST_CPUS;id++)
  if(host_pool.aps[id-1].session.host.cpu.active&&!fmp_call(id,FMP_RELEASE_VMCS,0,0))goto done;

#else
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
  uint64_t page=vm->aps[id-1].page;
  if(page&&(!host_pool.bsp.ops.vmclear(host_pool.bsp.ops.context,page)||!release(0,page)))fatal();
  vm->aps[id-1].page=0;
 }
#endif
 for(unsigned id=1;id<FW_CPU_COUNT;id++){
#ifdef SYLE_WINDOWS_GUEST
  if(!vcpu_tpr_release(&vm->aps[id-1].execution.tpr,pmm_free_page))goto done;
#endif
  if(!syle_vm_close_cpu(id,&vm->aps[id-1].execution.state))goto done;
  vm->aps[id-1]=(struct firmware_ap_cpu){0};
 }
 vm->smp=(__typeof__(vm->smp)){0};
 vm->selected_ap=1;
#endif
#ifdef SYLE_FAST_REFERENCE
 uint64_t ref_reads=host_pool.reference_clock.fast_reads;
 if(!m2_hv_ref_stop(&clock_source))goto done;
#endif
 if(host_pool.bsp.host.cpu.active&&!lvh_release_vmcs(&host_pool.bsp.host))goto done;
 if(!syle_vm_close_cpu(0,&vm->bsp.state))goto done;
#ifdef SYLE_WINDOWS_GUEST
#ifdef SYLE_WINDOWS_EXIT_PROFILE
#ifdef SYLE_HOST_PARALLEL
 for(unsigned id=0;id<FW_CPU_COUNT;id++){
  if(win_lists[id].page&&!pmm_free_page(win_lists[id].page))goto done;
  win_lists[id].page=0;win_lists[id].active=NULL;
 }
#endif
#endif
 if(!vcpu_tpr_release(&vm->bsp.tpr,pmm_free_page))goto done;
#endif
#ifdef SYLE_FIRMWARE_GRAPHICS
 struct fdp_stats display=firmware_display_stats();firmware_display_revoke();
 log_text("GFX.RELEASE generation=");log_hex(vm->control.generation);log_text(" configs=");log_hex(vm->devices.state?vm->devices.state->firmware_config.graphics.configurations:0);log_text(" dma=");log_hex(vm->devices.state?vm->devices.state->firmware_config.graphics.transfers:0);log_text(" frames=");log_hex(display.frames);log_text(" pixels=");log_hex(display.pixels);log_text(" last_hash=");log_hex(display.last_hash);log_text(" scanout_revoked=");log_hex(!firmware_display_stats().active);log_text("\n");
#endif
 if(vm->devices.backing.pending||vm->devices.backing.servicing||
    (vm->devices.state&&vm->devices.state->block_work.active))goto done;
 vfr_abort(&firmware_vm.devices.disk_ram);
 if(vm->devices.state)vm->devices.state->disk_attached=false;
#ifdef SYLE_FIRMWARE_PERSISTENT
 uint64_t disk_reads=vm->devices.disk?vm->devices.disk->reads:0;
 uint64_t disk_writes=vm->devices.disk?vm->devices.disk->writes:0;
 uint64_t disk_flushes=vm->devices.disk?vm->devices.disk->flushes:0;
#endif
 struct fwm_cpp_info mem_info={0};
 const bool mem_queried=fwm_cpp_query(&vm->memory,&mem_info);
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 if(win_warm_restart){
  if((!mem_queried||mem_info.phase!=fwm_cpp_retained)&&!fwm_cpp_retain(&vm->memory))goto done;
  vm->vm_handle=(struct syle_vm_handle){0};
  if(!syle_uefi_machine_reap()||!fmg_uefi_release_all(vm))goto done;
  vm->control.owned=vm->control.prepared=vm->control.running=vm->control.paused=false;result=0;goto done;
 }
#endif
 if((!mem_queried||mem_info.phase!=fwm_cpp_closed)&&!fwm_cpp_release(&vm->memory))goto done;
 if(pmm_get_stats().allocated_pages!=vm->control.baseline_pages){log_text("FMG.RELEASE page_balance_failed\n");goto done;}
 /* An early CREATE failure may not have installed the coordinator callback. */
 if(!syle_uefi_machine_reap()||!fmg_uefi_release_all(vm))goto done;
#ifdef SYLE_HOST_PARALLEL
 fmp_report();
#endif
 observation_deferred=false;observation_finished=true;console_sample_quiet=false;
#ifdef SYLE_FAST_REFERENCE
 log_text("FMG.HOST_REFERENCE fast_reads=");log_hex(ref_reads);log_text("\n");
#endif
#ifdef SYLE_TRACE_L2_CLOCK
 nested_clock_report();
#endif
#ifdef SYLE_WINDOWS_EXIT_PROFILE
 log_text("FMG.WINDOWS_PROFILE hpet_exits=");log_hex(win_exit_profile[0].count);
 log_text(" hpet_100ns=");log_hex(win_exit_profile[0].ticks);
 log_text(" pause_exits=");log_hex(win_exit_profile[1].count);
 log_text(" pause_100ns=");log_hex(win_exit_profile[1].ticks);log_text("\n");
#endif
 log_text("FMG.RELEASE generation=");log_hex(vm->control.generation);log_text(" pages_baseline=");log_hex(vm->control.baseline_pages);log_text(" pages_after=");log_hex(pmm_get_stats().allocated_pages);
 log_text(" vmx_active=");log_hex(host_pool.bsp.host.cpu.active);log_text(" vmxon=");log_hex(host_pool.bsp.host.cpu.page);log_text(" vmcs=");log_hex(host_pool.bsp.host.vmcs.page);log_text(" ept_released=");log_hex(!vm->memory.prepared);log_text(" adapter_revoked=");log_hex(!firmware_vm.devices.disk_ram.active);
 log_text(" reads=");log_hex(disk_reads);log_text(" writes=");log_hex(disk_writes);log_text(" flushes=");log_hex(disk_flushes);log_text(" irq5=");log_hex(vm->bsp.legacy_pic.irq5_receipts);
 log_text(" rx_sent=");log_hex(vm->control.rx_sent);log_text(" rx_delivered=");log_hex(vm->control.rx_delivered);log_text(" tx_produced=");log_hex(vm->control.tx_produced);log_text(" tx_received=");log_hex(vm->control.tx_received);
 log_text(" trace_failed=");log_hex(observation_trace.failed);log_text(" trace_dropped=");log_hex(observation_trace.dropped_bytes);log_text(" trace_encoded=");log_hex(observation_trace.encoded_bytes);log_text(" trace_summary_only1\n");
 vm->control.owned=vm->control.prepared=vm->control.running=vm->control.paused=false;result=0;
 done:fmg_leave(&saved);return result;
}
static int fmg_send(void*ctx,uint8_t b){
 if(!ctx)return -SYLE_GUEST_EBACKEND;
 return firmware_control_send(&((struct firmware_vm*)ctx)->control,b);
}
static int fmg_recv(void*ctx){
 if(!ctx)return -SYLE_GUEST_EBACKEND;
 return firmware_control_recv(&((struct firmware_vm*)ctx)->control);
}
static int fmg_space(void*ctx){
 if(!ctx)return -SYLE_GUEST_EBACKEND;
 return firmware_control_space(&((struct firmware_vm*)ctx)->control);
}
static const struct guest_backend fmg_ops={fmg_prepare,fmg_start,fmg_stop,fmg_release,fmg_send,fmg_recv,fmg_space};
bool firmware_managed_install(void){
 if(firmware_vm.control.installed||!disk_bytes||!hv_management_register(&fmg_ops,&firmware_vm,&fmg_resources,&host_pool))return false;
 /* Keep the large VM object in zero-initialized storage. Install precedes
  * host AP startup and every management operation. */
 const struct syle_host_lane_access access={&host_pool,fmg_lane_read,fmg_lane_write};
#ifdef SYLE_HOST_PARALLEL
 const unsigned lane_count=1+HOST_AP_LIMIT;
#else
 const unsigned lane_count=1;
#endif
 if(!syle_hv_bind_lane_access(lane_count,&access))return false;
 const struct vm_run_ops execution={&firmware_vm,fmg_begin_run,{fmg_service_cycle,fmg_schedule_peers,fmg_run_primary,fmg_clock_burst,fmg_complete_peers,fmg_dispatch_primary},3};
 if(!syle_vm_bind_execution(&execution,64))return false;
 firmware_vm.selected_ap=1;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL) && !defined(SYLE_RUNTIME_SMP)
 firmware_vm.vcpu_count=0;
#else
 firmware_vm.vcpu_count=SYLE_GUEST_VCPU_COUNT;
#endif
#ifdef SYLE_NESTED_VMX
 firmware_vm.nested_current=firmware_vm.nested;
#endif
 firmware_vm.control.installed=true;
 log_text("FMG.BACKEND_INSTALLED fixed_UEFI_writable_disk_profile1\n");return true;
}
