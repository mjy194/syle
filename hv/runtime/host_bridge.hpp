#ifndef SYLE_HV_RUNTIME_HOST_BRIDGE_HPP
#define SYLE_HV_RUNTIME_HOST_BRIDGE_HPP

/* Global runtime storage, host VMX/clock/cache primitives, and diagnostic sinks. */

#include "../../hvpp/vm/uefi_exits.h"
#include "../../hvpp/vm/devices/exit_context.h"
static struct syle_dev_exit_context firmware_dev_ctx;
static void firmware_init_dev_context(void);
#include "../../hvpp/vm/uefi_round_driver.h"
#include "../../hvpp/mach/managed_telemetry.h"
#include "../../hvpp/mach/firmware_memory_owner.h"
#include "../../hvpp/mach/firmware_machine.h"
#include "../../hvpp/mach/firmware_reports.h"
#include "../../hvpp/mach/firmware_start.h"
#include "../../hvpp/vm/msr_exit.h"
#include "../../hvpp/vm/firmware_dispatch.h"
#include "../../hvpp/vm/ap_instruction_route.h"
#include "../../hvpp/vm/devices/retiring_io.h"
#include "../../hvpp/mach/boot_storage.h"
#include "../../hvpp/vm/firmware_burst.h"
#include "../../hvpp/vm/devices/disk_exit_adapter.h"
#include "../../hvpp/vm/cr_exit.h"
#include "../../hvpp/vm/async_exits.h"
#include "../../hvpp/vm/entry_adapters.h"
#include "../../hvpp/vm/devices/legacy_adapters.h"
#include "../../hvpp/hv/vmx/mtrr_memory.hpp"
extern "C" {
#include "../uefi_control_abi.h"
}
extern "C" {
#include "../mach_profile.h"
}
#include "../../hvpp/hv/host/host_lane.h"
#include "../../hvpp/vm/runtime_abi.h"
#include "../../hvpp/vm/exit_dispatch.h"
#include "../../hvpp/vm/bsp_provider.h"
#include "../../hvpp/vm/hv_access.h"
#include "../../hvpp/vm/bsp_clock.h"
#include "../../hvpp/vm/vmem/instruction_fetch.h"
#include "../../hvpp/vm/vmem/execution_sync.h"
#include "../../hvpp/vm/run.h"
#include "../../hvpp/vm/vcpu/ext/pmu.h"
#include "../../hvpp/vm/vcpu/ext/debug_pf.h"
#include "../../hvpp/vm/vcpu/instructions.h"
#include "../../hvpp/vm/devices/pio_router.h"
#include "../../hvpp/vm/bus_legacy.h"
#include "../../hvpp/vm/guest_irq_runtime.h"
#include "../../hvpp/vm/vm_cpu_legacy.h"
#include "../../hvpp/hv/abi/cpu_abi.h"
#include "../../hvpp/vm/devices/pio_adapters.h"
#include "../../hvpp/vm/devices/legacy_runtime.h"
#include "../../hvpp/vm/devices/legacy_dispatch.h"
extern "C" {
#include "../arch/x86/vmx/io_instruction.h"
}
extern "C" {
#include "../core/firmware_capacity.h"
}
#ifdef SYLE_HOST_PARALLEL
extern "C" {
#include "../../include/syle/host_cpu.h"
}
#ifdef SYLE_WINDOWS_GUEST
static bool win_restart_host,win_warm_restart;
#endif
#define FMP_HOST_CPUS host_pool.count
#endif
#ifdef SYLE_KERNEL_DEBUG
extern "C" {
#include "../../include/syle/host_debug.h"
}
#endif
/* NONDEFAULT quiet-observer A/B; same timer/exit budgets.
 * Deferred diagnostic bytes are dumped only after guest execution stops. */
/* NONDEFAULT timer IRQ experiment; never a replacement for the frozen cache observer. */
#ifndef SYLE_FIRMWARE_IRQ_FIXTURE
#error "Explicit IRQ fixture required"
#endif
extern "C" {
#include "../firmware_timer_irq_session_import.h"
}
extern "C" {
#include "../firmware_timer_irq_delivery.h"
}
extern "C" {
#include "../firmware_irq_window.h"
}
extern "C" {
#include "../firmware_irq_apic.h"
}
extern "C" {
#include "../firmware_irq_cr8.h"
}
extern "C" {
#include "../firmware_irq_cr8_write.h"
}
extern "C" {
#include "../firmware_irq_lvt.h"
}
extern "C" {
#include "../firmware_cpu_mode_de.h"
}
extern "C" {
#include "../firmware_active_cpu_de.h"
}
extern "C" {
#include "../firmware_active_cpu_tsc.h"
}
extern "C" {
#include "../firmware_boot_cpu.h"
}
#define fcats_query fboot_query
#define fcp_efer_allowed fboot_efer_allowed
extern "C" {
#include "../firmware_tsc_read.h"
}
extern "C" {
#include "../firmware_debug_read.h"
}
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
extern "C" {
#include "../arch/x86/vmx/field_plan.h"
}
#include "../../hvpp/hv/vmx/nested/vmx_nested_batch.h"
#include "../../hvpp/vm/nested/orchestrator.h"
static_assert(SYLE_VMX_NESTED_MAX_FIELDS == LVP_MAX_FIELDS, "nested field plan capacity");
#ifdef SYLE_TRACE_L2_CLOCK
static struct syle_vm_nested_timer_counters nested_timer_counters[FW_CPU_CAPACITY];
#endif
#endif
#if defined(SYLE_FIRMWARE_DISK) && defined(SYLE_WINDOWS_GUEST)
#define ISA_HPET_LINE ioapic_set_irq
#else
#define ISA_HPET_LINE NULL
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
extern "C" {
#include "../arch/x86/vmx/retire.h"
}
extern "C" {
#include "../firmware_tpm_transaction.h"
}
extern "C" {
#include "../firmware_vars_rom.h"
}
#ifdef SYLE_FIRMWARE_CODE_ROM
extern "C" {
#include "../firmware_code_rom.h"
}
#endif
#ifdef SYLE_FIRMWARE_PAUSE
extern "C" {
#include "../firmware_pause.h"
}
#ifdef SYLE_FIRMWARE_HALT
extern "C" {
#include "../firmware_halt.h"
}
static bool halt_supported;
#endif

#endif
extern "C" {
#include "../guest_mmio_mov.h"
}
extern "C" {
#include "../firmware_vars_dirty_transaction.h"
}
extern "C" {
#include "../firmware_apic_accessed_transaction.h"
}
extern "C" {
#include "../firmware_apic_svr_dirty_transaction.h"
}
extern "C" bool fwb_kvm_environment(void);
extern "C" bool fwb_cache_allowed(void);
extern "C" bool fwb_kvm_maintain(void);
extern "C" {
#include "../firmware_lint0_quiet.h"
}
extern "C" {
#include "../firmware_platform_id.h"
}
extern "C" {
#include "../firmware_fwcfg_transaction.h"
}
#include "../../hvpp/vm/devices/firmware_piix_pm.h"
extern "C" {
#include "../firmware_preemption_resume.h"
}
extern "C" {
#include "../firmware_cmos.h"
}
#include "../../hvpp/vm/devices/firmware_cmos_access.h"
extern "C" {
#include "../linux_host_clock_hv.h"
}
extern "C" {
#include "../firmware_vcpu_host.h"
}
extern "C" {
#include "../firmware_cpu_mode.h"
}
extern "C" {
#include "../firmware_cpu_profile.h"
}
extern "C" {
#include "../firmware_pci_probe.h"
}
#include "../../hvpp/vm/devices/pic/masked.h"
extern "C" {
#include "../firmware_active_cpu.h"
}
extern "C" {
#include "../firmware_clock_apic_transaction.h"
}
extern "C" {
#include "../diagnostics/clock_cpuid.h"
}
extern "C" {
#include "../linux_vcpu_backend.h"
}
#include "../../hvpp/hv/vmx/cpu_native.h"
extern "C" {
#include "../../include/syle/host_memory.h"
}
extern "C" {
}
extern "C" {
#include "../../include/syle/host_log.h"
}
extern "C" const unsigned char firmware_probe_start[],firmware_probe_end[];
extern "C" {
#include "../core/firmware_vm_backing.h"
}
#include "../../hvpp/mach/mach_mem_api.h"
#include "../../hvpp/mach/firmware_mem_binding.hpp"
extern "C" {
#include "../core/firmware_vcpu.h"
}
#include "../../hvpp/vm/vcpu/state.h"
#include "../../hvpp/vm/vcpu/lapic_handoff.h"
#include "../../hvpp/vm/vcpu/lapic_transfer.h"
#include "../../hvpp/mach/umach_runtime.h"
/* Each executor publishes only to its own stable bank. The coordinator reads
 * after joining it and settling the entry's interrupt/event receipts. */
static enum lvs_result firmware_run_cpu(unsigned id,unsigned owner,struct lvs_state *bank,
 const struct lvs_ops *ops,enum lvs_result (*execute)(void *,struct lvs_state *,const struct lvs_ops *),void *context){
 struct firmware_vcpu_execution *cpu=0;
 if(!id)cpu=&firmware_vm.bsp;
#ifdef SYLE_GUEST_SMP
 else if(id<FW_CPU_COUNT)cpu=&firmware_vm.aps[id-1].execution;
#endif
 return syle_firmware_enter_cpu(cpu,firmware_vm.vm_handle,id,owner,bank,ops,execute,context);
}

#include "../../hvpp/hv/host/host_mp.h"
#include "../../hvpp/hv/host/host_pool.h"
#define host_pool (*syle_hv_host_pool_checked(sizeof(struct firmware_host_pool), \
    alignof(struct firmware_host_pool), SYLE_HOST_POOL_LAYOUT))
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
static bool vm_tsc_source_ready(const struct firmware_vm *vm){
 return syle_bsp_tsc_source_ready(&vm->tsc,&clock_source);
}
static bool tsc_source_ready(void){return vm_tsc_source_ready(&firmware_vm);}
#include "../../hvpp/support/diag_abi.h"
static void fmg_emit(uint8_t);
static bool fmg_input(struct firmware_vm *);
#ifdef SYLE_FIRMWARE_CONSOLE
extern "C" void log_serial_drain_mode(void);
#endif
static void diag_bind_sink(void){
 struct syle_diag_sink sink{};
 sink.text=log_text;sink.hex=log_hex;
#ifdef SYLE_FIRMWARE_CONSOLE
 sink.drain_mode=log_serial_drain_mode;
#endif
 syle_diag_bind(sink,
#if defined(SYLE_FIRMWARE_CONSOLE_PROBE) || defined(SYLE_FIRMWARE_DISK_PROBE)
 true
#else
 false
#endif
 );
}
#define observation_fatal syle_diag_dump_fail
#define observation_text syle_diag_text
#define observation_hex syle_diag_hex
#ifdef SYLE_FIRMWARE_CONSOLE
#include "../../hvpp/vm/devices/pci_serial.h"
static void console_live_byte(uint8_t b){syle_diag_console(b,fmg_emit);}
#endif
#ifdef SYLE_WINDOWS_GUEST
#ifdef SYLE_GUEST_SMP
static const char bsp_clock_readback[]="clock_readback";
#endif
#define win_first_exit syle_diag_first_exit
#endif
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL) && defined(SYLE_FIRMWARE_PERSISTENT)
#define SYLE_BOOT_PERF
static unsigned diag_tpr(void){return firmware_vm.bsp.firmware_apic.device.apic.irq.tpr;}
static void perf_irq_event(const char *event,unsigned vector,unsigned source,uint64_t rip){
 syle_diag_irq(SYLE_DIAG_IRQ_EVENT,event,vector,source,rip,diag_tpr());
}
static void perf_priority(const char *event,unsigned before,unsigned after,uint64_t rip){
 syle_diag_irq(SYLE_DIAG_IRQ_PRIORITY,event,0,before,rip,after);
}
static void perf_queue(const char *event,unsigned vector,unsigned source){
 syle_diag_irq(SYLE_DIAG_IRQ_QUEUE,event,vector,source,0,diag_tpr());
}
#define perf_mark syle_diag_stage
static void perf_early_mark(const char *stage);
#define BSP_BRANCH syle_diag_branch
#else
#define perf_irq_event(...) ((void)0)
#define perf_priority(...) ((void)0)
#define perf_queue(...) ((void)0)
#define perf_mark(stage) ((void)0)
#define perf_early_mark(stage) ((void)0)
#define BSP_BRANCH(name) ((void)0)
#endif
#define log_text observation_text
#define log_hex observation_hex
#ifdef SYLE_FAST_REFERENCE
#include "../../hvpp/hv/host/reference_clock.h"
extern "C" bool lvn_read_reference_tsc_page_msr(uint64_t*);
extern "C" bool lvn_write_reference_tsc_page_msr(uint64_t);
extern "C" bool linux_host_clock_native_tsc_scale(uint64_t *scale_out);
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
static bool clock_init(struct firmware_vm *vm){
 bool (*start_reference)(struct lhcr_source *,uint64_t)=0;
#ifdef SYLE_FAST_REFERENCE
#if !defined(SYLE_NESTED_VMX_TIMER) && !defined(SYLE_WINDOWS_GUEST)
 if(FW_CPU_COUNT>8)
#endif
  start_reference=m2_hv_ref_start;
#endif
 return syle_bsp_clock_init(&vm->bsp.firmware_apic,&clock_source,linux_host_clock_native_source,start_reference);
}
static struct syle_bsp_clock_sync_ops vm_clock_ops(struct firmware_vm *vm){
 (void)vm;
 struct syle_bsp_clock_sync_ops _ret{};
 _ret.source=&clock_source;
 _ret.domain=host_pool.bsp.host.vmcs.page;
#ifdef SYLE_WINDOWS_GUEST
 _ret.irq_runtime_active=vm->interrupts.active;
#endif
 _ret.irq_identity=irq_identity;
 _ret.observation_start=syle_diag_defer;
 _ret.observation_finish=syle_diag_finish;
 _ret.trace_text=log_text;
 _ret.trace_hex=log_hex;
 return _ret;
}
static bool vm_clock_sync(struct firmware_vm *vm){
 const struct syle_bsp_clock_sync_ops ops=vm_clock_ops(vm);
 return syle_bsp_clock_sync(&vm->bsp,&vm->tsc,&vm->devices->state->pci.pm,&ops);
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
alignas(16) static unsigned char fallback_stack[4096];
extern "C" const unsigned char firmware_vars_start[],firmware_vars_end[];
static __attribute__((noreturn)) void fatal(void){observation_fatal();panic("OVMF.CLOCK_APIC unsafe host/ownership");}
static __attribute__((noreturn)) void fallback(void){fatal();}
static uint64_t alloc(void*x){(void)x;return pmm_alloc_page();}
static bool release(void*x,uint64_t p){(void)x;return pmm_free_page(p)!=0;}
static void*map(void*x,uint64_t p){(void)x;return paging_phys_to_virt(p);}
static syle::vmx::mtrr_snapshot wb_snapshot;
static bool wb_snapshot_ready;
static bool wb(void*x,uint64_t p){
 (void)x;
 if(!paging_page_rw_wb(p))return false;
 if(!wb_snapshot_ready){
  if(!syle::vmx::mtrr_snapshot::capture(wb_snapshot))return false;
  wb_snapshot_ready=true;
 }
 return wb_snapshot.is_wb_page(p);
}
static const struct sg_memory_ops memory_ops={0,alloc,release,map,wb};
#ifdef SYLE_HOST_PARALLEL
#include "../../hvpp/vm/runtime_parallel.h"
#ifdef SYLE_NESTED_VMX
static enum lvs_result fmp_nested_run(struct nested_l1_context *,bool);
#endif
#define FW_SWITCH(from,to) syle_rp_switch_vm(&firmware_vm,FW_CPU_COUNT,from,to)
#define FW_SHARED_INVEPT() fw_memory_synchronize(firmware_vm.memory)
#define FW_AP_RUN() syle_hv_run_remote(&firmware_ap.execution.state,&firmware_ap.execution.state_ops,fmp_run_guest,fatal)
#define FW_QUIESCENT() fmp_quiescent()
#else
#define FW_SWITCH(from,to) lvb_switch_current(&host_pool.bsp.backend,from,to)
#define FW_SHARED_INVEPT() fw_memory_synchronize(firmware_vm.memory)
#define FW_AP_RUN() firmware_run_cpu(firmware_vm.selected_ap,0,&firmware_ap.execution.state,&firmware_ap.execution.state_ops,0,0)
#define FW_QUIESCENT() (!paging_ap_start_attempted())
#endif
static bool fw_memory_synchronize(struct firmware_memory *memory){
 auto *binding=static_cast<syle::mach::firmware_mem_binding *>(firmware_vm.memory_binding);
 return binding&&memory==firmware_vm.memory&&binding->synchronize();
}
[[maybe_unused]] static bool fw_memory_can_enter(void){
 auto *binding=static_cast<const syle::mach::firmware_mem_binding *>(firmware_vm.memory_binding);
 return binding&&binding->can_enter();
}
static bool rd(uint32_t f,uint64_t*v){return syle_hv_read_lane(syle_hv_selected_lane(),f,v);}
static bool traced_rd(uint32_t f,uint64_t*v){
 if(rd(f,v))return true;
 syle_diag_finish();
 log_text("OVMF.CLOCK_APIC vmread_failed field=");log_hex(f);log_text("\n");return false;
}
static bool rd_ctx(void *ctx,uint32_t f,uint64_t *v){(void)ctx;return rd(f,v);}
static bool wr(uint32_t f,uint64_t v){return syle_hv_write_lane(syle_hv_selected_lane(),f,v);}
static bool pic_write(void*x,uint32_t f,uint64_t v){(void)x;return wr(f,v);}
static bool safe(void){uint64_t a,b,c;__asm__ volatile("mov %%cr0,%0":"=r"(a));__asm__ volatile("mov %%cr3,%0":"=r"(b));__asm__ volatile("mov %%cr4,%0":"=r"(c));return syle_hv_host_pool_control_intact(firmware_vm.bsp.state.host_dirty,a,b,c);}
extern "C" bool syle_vm_host_safe(void){return safe();}
extern "C" void syle_vm_host_fatal(void){fatal();}
extern "C" bool syle_vm_clock_sync(void){return clock_sync();}
extern "C" bool syle_vm_clock_sync_vm(struct firmware_vm *vm){return vm&&vm_clock_sync(vm);}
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
static bool debug_pf_control(struct firmware_vcpu_execution *vcpu){
 bool wanted=host_debug_pf_armed() && win_irq_active();
 return vcpu_debug_pf_configure(&vcpu->debug_pf,wanted,0,rd_ctx,pic_write);
}
static bool debug_pf_exit(unsigned,struct firmware_vcpu_execution*,uint64_t);
#endif
static bool de_gate(struct fcmd_gate*g){
 bool allow_guest_db=false,debug_pf_armed=false;
#ifdef SYLE_WINDOWS_GUEST
 allow_guest_db=win_irq_active();
#endif
#ifdef SYLE_DEBUG_L1_PF
 debug_pf_armed=firmware_vm.bsp.debug_pf.armed;
#endif
 return syle_vcpu_debug_gate(cpu.basic_edx,allow_guest_db,firmware_vm.bsp.legacy_pic.active,debug_pf_armed,g);
}
static bool de_mode_gate_cb(void *c,struct fcmd_gate *gate){(void)c;return de_gate(gate);}
static bool de_mode_write(const struct cpu_control_state *current,enum fcm_register reg,uint64_t value,struct cpu_control_state*out){
 struct syle_bsp_mode_write_ops ops{};
 ops.ram_size=firmware_vm.memory->layout.ram.size;
#ifdef SYLE_WINDOWS_GUEST
 ops.extra_cr4_mask=FCM_EXTRA;
 ops.allowed_extra_cr4=firmware_vm.bsp.native.extra_cr4;
#endif
#ifdef SYLE_NESTED_VMX
 ops.nested_policy=true;
 ops.nested_enabled=firmware_vm.nested_enabled;
 ops.nested_vmcs_root_active=firmware_vm.nested_current->vmcs.root!=0;
#endif
 ops.read_gate=de_mode_gate_cb;
 ops.dispatch_write=fcmd_write;
 return syle_bsp_mode_write(current,reg,value,out,&ops);
}
static bool bsp_quiescent_cb(void *c){(void)c;return FW_QUIESCENT();}
static bool irq_identity_cs_cb(void *c,uint64_t cs,uint64_t cs_ar){
 (void)c;
#ifdef SYLE_FIRMWARE_DISK
 return disk_cs_identity(cs,cs_ar);
#else
 return !(cs&7)&&(cs_ar&~UINT64_C(1))==0xa09a;
#endif
}
static bool irq_identity(void){
 struct fcmd_gate gate;if(!de_gate(&gate))return false;
 uint64_t current=UINT64_MAX,flags,expected_primary,expected_pin,expected_entry;unsigned char bad;
 __asm__ volatile("pushfq;pop %0":"=r"(flags));
 __asm__ volatile("vmptrst %1;setna %0":"=qm"(bad),"=m"(current)::"cc","memory");
 if(!irq_planned(0x4002,&expected_primary))return false;
#ifdef SYLE_WINDOWS_GUEST
 expected_primary=win_primary_controls(expected_primary);
#endif
 if(!irq_planned(0x4000,&expected_pin)||!irq_planned(0x4012,&expected_entry))return false;
 struct syle_bsp_irq_identity_ops v{};
 v.vmptrst_bad=bad!=0;
 v.current_vmcs=current;
 v.bsp_vmcs_page=host_pool.bsp.host.vmcs.page;
 v.host_ready=host_pool.bsp.host.ready;
 v.host_quarantined=host_pool.bsp.host.quarantined;
 v.host_safe=safe();
 v.host_flags=flags;
 v.lvn_armed_rip=lvn_armed_rip!=0;
 v.gate_primary=gate.primary_controls;
 v.expected_primary=expected_primary;
 v.irq_window_armed=firmware_vm.bsp.irq_window.armed||firmware_vm.bsp.legacy_pic.window;
 v.expected_secondary=bsp_secondary_controls();
 v.expected_eptp=firmware_vm.memory->eptp;
 v.expected_pin=expected_pin;
 v.gate_entry=gate.entry_controls;
 v.expected_entry=expected_entry;
#ifdef SYLE_WINDOWS_GUEST
 v.efer_allowed_mask=UINT64_C(0x801);
#else
 v.efer_allowed_mask=UINT64_C(1);
#endif
 v.cr4_allowed_mask=UINT64_C(0x26f8)|FCM_PCE|FCM_EXTRA;
 v.quiescent=bsp_quiescent_cb;
 v.rd=rd;
 v.host_events_exit=fag_host_events_exit;
 v.cs_identity_ok=irq_identity_cs_cb;
 return syle_bsp_irq_identity(&v);
}
static bool cache_sample(void*ctx){(void)ctx;return safe()&&clock_sync();}
/* Fixed single stopped-vCPU fixture. Current VMCS, not just the planner,
 * must bind the owned EPT and disable VPID before guest-page-table mutation.
 * VM entry then invalidates VPID0 linear/combined translations. */
static bool dirty_admit(void){
 uint64_t flags;
 __asm__ volatile("pushfq;pop %0":"=r"(flags));
 struct syle_bsp_dirty_admit_ops v{};
 v.host_safe=safe();
 v.host_flags=flags;
 v.lvn_armed_rip=lvn_armed_rip!=0;
 v.expected_secondary=bsp_secondary_controls();
 v.expected_eptp=firmware_vm.memory->eptp;
 v.quiescent=bsp_quiescent_cb;
 v.rd=traced_rd;
 return syle_bsp_dirty_admit(&v);
}
static bool reg_read(unsigned,uint64_t*);
static void io_instruction_diag(uint64_t rip);
static size_t io_instruction_fetch(uint64_t rip,uint8_t bytes[15]);
static void fill_pte_walk_view(const struct fmm_memory *m,uint64_t linear,uint64_t physical,
                               struct syle_pte_walk_view *out){
 struct fmm_vars_diagnostic d;
 if(!fmm_diagnose_vars_write(m,linear,physical,&d))return;
 out->valid=true;out->mode_ok=d.mode_ok;out->canonical=d.canonical;
 out->read_ok=d.read_ok;out->write_ok=d.write_ok;
 out->read_gpa=d.read_gpa;out->read_attributes=d.read_attributes;
 out->write_gpa=d.write_gpa;out->write_attributes=d.write_attributes;
 out->stop=(unsigned)d.stop;out->count=d.count<4u?d.count:4u;
 for(unsigned i=0;i<out->count;i++){out->entry_gpa[i]=d.entries[i].entry_gpa;out->entry_value[i]=d.entries[i].value;}
}
/* Read-only rejection evidence. Never authorizes retry/resume or touches A/D. */
static void apic_id_diagnose(const struct fmm_memory*m,const struct fat_exit*e){
 static const unsigned mapregs[16]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 uint64_t regs[16];for(unsigned i=0;i<16;i++)regs[i]=i==4?e->rsp:firmware_vm.bsp.native.gpr[mapregs[i]];
 uint8_t bytes[15];size_t n=fmm_fetch(m,e->rip,bytes);struct guest_mmio_mov mov={};
 bool decoded=n&&guest_mmio_mov_decode(bytes,n,e->rip,regs,&mov);
 struct syle_apic_id_diag_view v{};
 v.rip=e->rip;
 v.io_fetch=io_instruction_fetch;
 v.decoded=decoded;
 v.decoded_linear=mov.linear;
 v.next_rip=mov.next_rip;
 v.observed_gla=e->linear;
 v.observed_gpa=e->physical;
 v.cr0=m->cr0;
 v.cr3=m->cr3;
 v.cr4=m->cr4;
 v.efer=m->efer;
 v.advanced_ept_info=m->advanced_ept_info;
 fill_pte_walk_view(m,e->linear,e->physical,&v.walk);
 syle_report_apic_id_diag(&v);
}
/* Read-only evidence on the stopped-vCPU. No A/D, timer or device update. */
static void irq_lvt_diagnose(const struct fmm_memory*m,const struct fat_exit*e){
 static const unsigned rm[16]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 struct syle_irq_lvt_diag_view v={};
 for(unsigned i=0;i<16;i++)v.regs[i]=i==4?e->rsp:firmware_vm.bsp.native.gpr[rm[i]];
 uint8_t bytes[15];size_t n=fmm_fetch(m,e->rip,bytes);struct guest_mmio_mov plan={};
 v.decoded=n&&guest_mmio_mov_decode(bytes,n,e->rip,v.regs,&plan);
 v.rip=e->rip;v.io_fetch=io_instruction_fetch;
 v.width=plan.width;v.write=plan.write;v.reg=plan.reg;
 v.store_value=plan.store_value;v.linear=plan.linear;v.next_rip=plan.next_rip;
 v.observed_gla=e->linear;v.observed_gpa=e->physical;
 v.rflags=e->rflags;v.blocking=e->blocking;v.pending_debug=e->pending_debug;v.entry_event=e->entry_event;
 v.timer_last=firmware_vm.bsp.irq_session.owner.last;v.timer_origin=firmware_vm.bsp.irq_session.owner.origin;
 v.timer_deadline=firmware_vm.bsp.irq_session.owner.deadline_bus;v.timer_period=FTI_PERIOD_BUS;
 v.timer_expirations=firmware_vm.bsp.irq_session.owner.expirations;
 v.timer_pending=firmware_vm.bsp.irq_session.owner.pending;v.timer_isr=firmware_vm.bsp.irq_session.owner.in_service;
 v.timer_reserved=firmware_vm.bsp.irq_session.owner.reserved;v.active_attempt=firmware_vm.bsp.irq_session.active_attempt;
 v.timer_terminal=firmware_vm.bsp.irq_session.owner.terminal;v.source_epoch=firmware_vm.bsp.firmware_apic.epoch;
 fill_pte_walk_view(m,e->linear,e->physical,&v.walk);
 syle_report_irq_lvt_diag(&v);
}
static bool cache_maintain(void*ctx){
 return syle_vcpu_cache_maintain(static_cast<bool *>(ctx),lvn_armed_rip!=0,fwb_cache_allowed,fwb_kvm_maintain);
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
 uint64_t cr0_0=0,cr0_1=0,cr4_0=0,cr4_1=0;
 syle_hv_cr0_fixed(&cr0_0,&cr0_1);
 syle_hv_cr4_fixed(&cr4_0,&cr4_1);
 struct cpu_arch_backend backend{};
 backend.vmcs={page,cpu_state_read,cpu_state_write};
 backend.identity=cpu_state_identity;
 backend.fixed={cr0_0,cr0_1,cr4_0,cr4_1};
 backend.controls=&vcpu->mode;
 return syle_vcpu_bind_architecture(&vcpu->state,&backend);
}
static bool vcpu_reg_read(uint64_t g[15],unsigned n,uint64_t*v){return cpu_gpr_read(g,n,v,0,cpu_state_read);}
static bool reg_read(unsigned n,uint64_t*v){return vcpu_reg_read(firmware_vm.bsp.native.gpr,n,v);}
static bool vcpu_reg_write(uint64_t g[15],unsigned n,uint64_t v){return cpu_gpr_write(g,n,v,0,cpu_state_write);}
static bool reg_write(unsigned n,uint64_t v){return vcpu_reg_write(firmware_vm.bsp.native.gpr,n,v);}
static bool mode_commit_failed(void){log_text("OVMF.IRQ mode_commit_failed_effects_not_rolled_back_no_reentry\n");if(firmware_vm.bsp.irq_session.ready){firmware_vm.bsp.irq_session.failed=true;fti_quarantine(&firmware_vm.bsp.irq_session.owner);}return false;}
static bool commit_vcpu_mode(struct cpu_control_state *current,const struct cpu_control_state*n){
 uint64_t cr0_0=0,cr0_1=0,cr4_0=0,cr4_1=0;
 syle_hv_cr0_fixed(&cr0_0,&cr0_1);
 syle_hv_cr4_fixed(&cr4_0,&cr4_1);
 const struct cpu_fixed_bits caps={cr0_0,cr0_1,cr4_0,cr4_1};
 const struct cpu_vmcs_io io={0,cpu_state_read,cpu_state_write};
 const enum cpu_control_result result=cpu_control_commit(current,n,&caps,&io);
 return result==CPU_CONTROL_COMMITTED||(result==CPU_CONTROL_PARTIAL&&mode_commit_failed());
}
static bool commit_mode(const struct cpu_control_state*n){return commit_vcpu_mode(&firmware_vm.bsp.mode,n);}
static size_t vm_instruction_fetch(struct firmware_vm *vm,uint64_t rip,uint8_t bytes[15]){
 const struct syle_instruction_fetch_ops ops={rd,fmm_fetch,log_text};
 return syle_instruction_fetch(vm->memory,rip,bytes,&ops);
}
static size_t io_instruction_fetch(uint64_t rip,uint8_t bytes[15]) {
 return vm_instruction_fetch(&firmware_vm,rip,bytes);
}
static void io_instruction_diag(uint64_t rip) {
 syle_report_io_instruction_diag(rip,io_instruction_fetch);
}
/* CR8 is the virtual task-priority class, not host CR8 or current PPR.
 * This isolated access cannot retire ISR or alter any timer ownership. */
static bool cr8_clock_sync_cb(void *c){(void)c;return clock_sync();}
static bool cr8_irq_identity_cb(void *c){(void)c;return irq_identity();}
#ifdef SYLE_WINDOWS_GUEST
static bool cr8_select_fiap_cb(void *c,bool *ready){
 (void)c;return fiap_select(&firmware_vm.bsp.firmware_apic.device,&firmware_vm.bsp.irq_session,ready);
}
static void cr8_priority_cb(void *c,const char *src,uint8_t before,uint8_t after,uint64_t rip){
 (void)c;(void)src;(void)before;(void)after;(void)rip;
 perf_priority(src,before,after,rip);
}
#else
static void cr8_sample_log_cb(void *c,struct syle_bsp_cr8_log_state *out){
 (void)c;
 *out=(struct syle_bsp_cr8_log_state){
  .reserved=firmware_vm.bsp.irq_session.owner.reserved,
  .active_attempt=firmware_vm.bsp.irq_session.active_attempt,
  .phase=firmware_vm.bsp.irq_session.event.phase,
  .last=firmware_vm.bsp.irq_session.owner.last,
  .deadline_bus=firmware_vm.bsp.irq_session.owner.deadline_bus,
  .period_bus=FTI_PERIOD_BUS,
  .tpr=firmware_vm.bsp.firmware_apic.device.apic.irq.tpr,
  .in_service=firmware_vm.bsp.irq_session.owner.in_service,
  .pending=firmware_vm.bsp.irq_session.owner.pending,
  .terminal=firmware_vm.bsp.irq_session.owner.terminal,
 };
}
static int cr8_firmware_cb(void *c,bool write,const struct fmm_memory *m,const struct fat_exit *e,unsigned len){
 (void)c;
 return (int)(write
  ?fir8_write(&firmware_vm.bsp.firmware_apic.device,&firmware_vm.bsp.irq_session,firmware_vm.bsp.native.gpr,m,e,len,true,0,irq_write)
  :fir8_read(&firmware_vm.bsp.firmware_apic.device,&firmware_vm.bsp.irq_session,firmware_vm.bsp.native.gpr,m,e,len,true,0,irq_write));
}
#endif
static bool irq_cr8_access(uint64_t rip,uint64_t q,unsigned len,uint64_t flags,
 uint64_t blocking,uint64_t pending_debug,uint32_t vector){
 struct syle_bsp_cr8_ops ops{};
 ops.memory=firmware_vm.memory;
 ops.gpr=firmware_vm.bsp.native.gpr;
 ops.irq_session_ready=firmware_vm.bsp.irq_session.ready;
 ops.diag_rip=io_instruction_diag;
 ops.clock_sync=cr8_clock_sync_cb;
 ops.irq_identity=cr8_irq_identity_cb;
 ops.rd=traced_rd;
#ifdef SYLE_WINDOWS_GUEST
 ops.direct_tpr_mode=true;
 ops.direct_irq_active=win_irq_active();
 ops.priority_tpr=win_irq_active()?&firmware_vm.bsp.lapic.irq.tpr:&firmware_vm.bsp.firmware_apic.device.apic.irq.tpr;
 ops.select_firmware_apic=cr8_select_fiap_cb;
 ops.fetch_mem=fmm_fetch;
 ops.boot_cr_encoding=fboot_cr_encoding;
 ops.reg_read=vcpu_reg_read;
 ops.reg_write=vcpu_reg_write;
 ops.irq_write=irq_write;
 ops.on_priority=cr8_priority_cb;
#else
 ops.sample_log=cr8_sample_log_cb;
 ops.firmware_cr8=cr8_firmware_cb;
#endif
 return syle_bsp_cr8_access(rip,q,len,flags,blocking,pending_debug,vector,&ops);
}
#if defined(SYLE_FIRMWARE_PAUSE) && defined(SYLE_GUEST_SMP)
static bool pause_read(void*x,uint32_t field,uint64_t*value){(void)x;return traced_rd(field,value);}
#endif

#endif /* SYLE_HV_RUNTIME_HOST_BRIDGE_HPP */
