#ifndef SYLE_HV_RUNTIME_PLATFORM_DEVICES_HPP
#define SYLE_HV_RUNTIME_PLATFORM_DEVICES_HPP

/* Console, early storage/disk transport, legacy ISA, and GP policy platform adapters. */

#if defined(SYLE_FIRMWARE_HALT) || defined(SYLE_FIRMWARE_CONSOLE)
#include "../../hvpp/vm/firmware_observe.h"
#endif
#ifdef SYLE_FIRMWARE_CONSOLE
#if defined(SYLE_FIRMWARE_CONSOLE_PROBE) || defined(SYLE_FIRMWARE_DISK_PROBE)
static bool console_probe_complete;
#endif
static size_t console_io_fetch(void*x,uint64_t rip,uint8_t b[15]){(void)x;return io_instruction_fetch(rip,b);}
static struct syle_console_io firmware_console_io(void){return (struct syle_console_io){0,console_io_fetch,pic_write};}
static bool console_dispatch(uint64_t rip,uint64_t q,unsigned len){
 if(!irq_identity()||!syle_diag_ok())return false;
 struct syle_console_io io=firmware_console_io();bool emitted=false;uint8_t byte=0;
 if(!syle_console_dispatch(&firmware_vm.devices->state->console,firmware_vm.bsp.native.gpr,rip,q,len,&io,&emitted,&byte))return false;
 if(emitted){
  console_live_byte(byte);
#if defined(SYLE_FIRMWARE_CONSOLE_PROBE) || defined(SYLE_FIRMWARE_DISK_PROBE)
  if(firmware_vm.devices->state->console.received>=32 &&
     syle_console_matches(syle_diag_console_data(),syle_diag_console_count(),"\nSYLE_CONSOLE_OK_20261117\r")>=1 &&
     syle_console_matches(syle_diag_console_data(),syle_diag_console_count(),"Shell>")>=3)console_probe_complete=true;
#endif
 }
 return true;
}
static bool console_poll(void){return syle_console_poll(&firmware_vm.devices->state->console,0,0);}
#endif
#ifdef SYLE_FIRMWARE_DISK
#include "../../hvpp/vm/persistent_runtime.h"
#include "../../hvpp/vm/devices/virtio_blk/ram_adapter.h"
extern "C" {
#include "../../include/syle/host_log.h"
}

#ifdef SYLE_WINDOWS_GUEST
static bool firmware_irq_line(struct firmware_vm*,unsigned,bool);
static bool win_irq_active(void);
#endif
static bool persistent_irq(struct firmware_vm*,bool);
#ifdef SYLE_BOOT_PERF
static bool persistent_drain(struct firmware_vm*);
/* Transfer the early binding once, retaining driver and DMA ownership. */
static struct host_block_binding boot_store;
extern "C" void firmware_early_storage(void){
 diag_bind_sink();
 log_text("EARLY.PAGING_READY storage_probe_begin\n");
 if(!host_block_bind(&boot_store))log_text("EARLY.STORAGE_PROBE_FAILED\n");
}
#endif

#include "../../hvpp/vm/legacy_disk_runtime.h"
#ifdef SYLE_WINDOWS_GUEST
extern "C" {
#include "../arch/x86/code_segment.h"
}
#endif
#include "../../hvpp/vm/devices/pio_adapters.h"
extern "C" {
#include "../arch/x86/vmx/io_instruction.h"
}
extern "C" {
#include "../arch/x86/vmx/retire.h"
}
#include "../../hvpp/vm/devices/linux_port80.h"
#include "../../hvpp/vm/vcpu/ext/debug.h"
#include "../../hvpp/vm/vcpu/msr.h"
#include "../../hvpp/vm/devices/pit/channel2.h"
extern "C" {
#include "../firmware_boot_invlpg.h"
}
extern "C" {
#include "../linux_microcode_model.h"
}
#include "../../hvpp/vm/vcpu/msr.h"
extern "C" {
#include "../firmware_boot_cpu.h"
}
#include "../../hvpp/vm/vcpu/msr.h"
extern "C" {
#include "../firmware_irq_lvt.h"
}
extern "C" {
#include "../firmware_disk.h"
}
#include "../../hvpp/vm/devices/virtio_blk/ram_adapter.h"
/* Explicit profile adapter: no token replacement of transport APIs. */
static bool disk_transport_init(struct firmware_vm *vm,struct vro_io io,const uint8_t *bytes,size_t size){
#ifdef SYLE_FIRMWARE_PERSISTENT
 bool retain=false;
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 retain=win_warm_restart;
#endif
#ifdef SYLE_BOOT_PERF
 return syle_persistent_init(&vm->devices->backing,vm->devices->disk,io,bytes,size,retain,&boot_store,true);
#else
 return syle_persistent_init(&vm->devices->backing,vm->devices->disk,io,bytes,size,retain,0,false);
#endif
#else
 return vrt_init(vm->devices->disk,io,bytes,size);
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
extern "C" bool firmware_disk_bind(const void*p,size_t n){
 if(disk_bytes||!p||n!=64u*1024u*1024u)return false;
 disk_bytes=static_cast<const uint8_t *>(p);disk_size=n;return true;
}
static bool disk_port(const struct firmware_vm *vm,uint16_t p){
 return syle_disk_port(vm,p,syle_mach_active_profile()->persistent);
}
static bool disk_read_field(void*x,uint32_t field,uint64_t*out){(void)x;return rd(field,out);}
static bool disk_config_cb(void *disk,unsigned off,unsigned width,bool write,uint32_t *value){
 return disk_transport_config(static_cast<firmware_disk_device *>(disk),off,width,write,value);
}
static bool disk_pio_cb(void *disk,uint16_t port,unsigned width,bool write,uint32_t *value){
 return disk_transport_io(static_cast<firmware_disk_device *>(disk),port,width,write,value);
}
static bool disk_cpu_io(struct firmware_vm *vm,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len,bool config){
 struct syle_disk_exit_ops ops{};
 ops.writable=syle_mach_active_profile()->persistent;
 ops.fetch=vm_instruction_fetch;
 ops.observe=syle_diag_ok;
 ops.read=disk_read_field;
 ops.write=pic_write;
#ifdef SYLE_FIRMWARE_PERSISTENT
 ops.irq=persistent_irq;
#endif
#ifdef SYLE_BOOT_PERF
 ops.perf=true;
 ops.drain=persistent_drain;
 ops.clock=fmp_tsc;
#endif
 ops.config=disk_config_cb;
 ops.pio=disk_pio_cb;
 return syle_disk_cpu_io(vm,g,rip,q,len,config,&ops);
}
static bool disk_dispatch(uint64_t rip,uint64_t q,unsigned len,bool config){
 return irq_identity()&&disk_cpu_io(&firmware_vm,firmware_vm.bsp.native.gpr,rip,q,len,config);
}
static bool disk_clock_ready(void){return clock_source.sample&&clock_source.properties.verified&&clock_source.properties.invariant&&clock_source.properties.hz==10000000&&firmware_vm.bsp.firmware_apic.epoch==clock_source.properties.epoch;}
static bool disk_linux_msr_supported(uint32_t id){
 return syle_ldr_linux_msr_supported(id);
}
struct disk_msr_ctx { struct lvs_state *saved; struct lmc_state *microcode; };
static bool disk_msr_gs_cb(void *c,uint64_t g[15],uint64_t rip,uint64_t gs,unsigned reason,unsigned len){
 (void)c;return lgsc_apply(g,rip,gs,0,reason,len,0,pic_write);
}
static bool disk_msr_ucode_cb(void *c,uint64_t g[15],uint64_t rip,unsigned reason,unsigned len){
 return lmc_msr(((struct disk_msr_ctx*)c)->microcode,g,rip,0,reason,len,0,pic_write);
}
static bool disk_msr_cpuid_cb(void *c,uint32_t leaf,uint32_t *a,uint32_t *b,uint32_t *cc,uint32_t *d){
 (void)c;struct fcp_result r;if(!fboot_query(&cpu,disk_clock_ready(),leaf,0,&r))return false;
 *a=r.a;*b=r.b;*cc=r.c;*d=r.d;return true;
}
static bool disk_msr_sysenter_cb(void *c,uint64_t g[15],uint64_t rip,unsigned reason,unsigned len,uint32_t bd,uint32_t ed){
 (void)c;return lse_apply(g,rip,0,reason,len,bd,ed,0,disk_read_field,0,pic_write);
}
static bool disk_msr_bank_cb(void *c,uint64_t g[15],uint64_t rip,unsigned reason,unsigned len,uint32_t bd,uint32_t ed,uint64_t fs){
 return lmbr_apply(g,rip,0,reason,len,bd,ed,fs,((struct disk_msr_ctx*)c)->saved,0,pic_write);
}
static bool disk_cpu_msr(uint64_t g[15],struct lvs_state *saved,struct lmc_state *microcode,uint64_t rip,unsigned reason,unsigned len){
 struct disk_msr_ctx mctx={saved,microcode};
 struct syle_ldr_msr_ops ops{};
 ops.ctx=&mctx;
#ifdef SYLE_NESTED_VMX
 ops.nested_enabled=firmware_vm.nested_enabled;
#endif
 ops.fetch=io_instruction_fetch;
 ops.rd=rd;
 ops.wr=pic_write;
 ops.apply_gs=disk_msr_gs_cb;
 ops.apply_microcode=disk_msr_ucode_cb;
 ops.query_cpuid=disk_msr_cpuid_cb;
 ops.apply_sysenter=disk_msr_sysenter_cb;
 ops.apply_msr_bank=disk_msr_bank_cb;
 return syle_ldr_cpu_msr(g,rip,reason,len,&ops);
}
static bool disk_gs_msr(uint64_t rip,unsigned reason,unsigned len){
 return disk_cpu_msr(firmware_vm.bsp.native.gpr,&firmware_vm.bsp.state,&firmware_vm.bsp.microcode,rip,reason,len);
}
static bool disk_cr_encoding(uint64_t rip,uint64_t q,unsigned len){
 uint8_t bytes[15];size_t n=io_instruction_fetch(rip,bytes);return fboot_cr_encoding(q,len,bytes,n);
}
#ifndef SYLE_WINDOWS_GUEST
static bool disk_invlpg_invept_cb(void *c){(void)c;return FW_SHARED_INVEPT();}
#endif
static bool disk_cpu_invlpg(const uint64_t g[15],uint64_t rip,uint64_t linear,unsigned len,bool scaled_tsc){
 struct syle_ldr_invlpg_ops ops{};

 ops.expected_eptp=firmware_vm.memory->eptp;
#ifdef SYLE_WINDOWS_GUEST
 ops.fast_cpl0_only=true;
#else
#ifdef SYLE_RUNTIME_PARALLEL
 ops.need_invept=(FW_CPU_COUNT<=32);
#else
 ops.need_invept=true;
#endif
 ops.fetch=io_instruction_fetch;
 ops.decode_invlpg=fbinv_decode;
 ops.invept=disk_invlpg_invept_cb;
#endif
 ops.rd=rd;
 ops.wr=pic_write;

 return syle_ldr_cpu_invlpg(g,rip,linear,len,scaled_tsc,&ops);
}

static bool disk_pit2_io(uint64_t rip,uint64_t q,unsigned len){
 uint8_t bytes[15];unsigned n=(unsigned)io_instruction_fetch(rip,bytes);
 if(!vmx_scalar_io_encoding(q,len,bytes,n)||!clock_sync()||!irq_identity())return false;
 return syle_legacy_pit2_io(&firmware_vm.devices->state->pit2,&firmware_vm.devices->state->pit2_ready,
  firmware_vm.bsp.firmware_apic.reference,firmware_vm.bsp.firmware_apic.clock.timer.origin,
  firmware_vm.bsp.native.gpr,rip,q,len,pic_write);
}

#include "../../hvpp/vm/devices/legacy_isa.h"
extern "C" {
#include "../linux_pic04_runtime.h"
}
static bool disk_tick(struct firmware_vm *vm){
 return syle_legacy_tick(vm->devices->state,&vm->bsp.firmware_apic,ISA_HPET_LINE);
}
static bool disk_legacy_init(struct firmware_vm *vm){
#ifdef SYLE_WINDOWS_GUEST
 const uint8_t pic_sources=57; /* timer, PCI serial, ISA UART, block IRQ */
#else
 const uint8_t pic_sources=49; /* timer, ISA UART, block IRQ */
#endif
 return syle_legacy_init(vm->devices->state,pic_sources,syle_mach_active_profile()->guest_smp,
  &vm->bsp.firmware_apic,ISA_HPET_LINE);
}
static size_t isa_fetch(void *ctx,uint64_t rip,uint8_t bytes[15]){return vm_instruction_fetch(static_cast<struct firmware_vm *>(ctx),rip,bytes);}
static bool disk_legacy_io(struct firmware_vm *vm,uint64_t primary_caps,bool intercept_db,uint64_t rip,uint64_t q,unsigned len,uint64_t flags){
 const struct syle_uart_io uart={vm,isa_fetch,rd,irq_write,console_live_byte};
 struct syle_pic_io pic{};
 pic.identity=irq_identity;
 pic.rd=rd;
 pic.write=irq_write;
 pic.log=log_text;
 const struct syle_bsp_clock_sync_ops clock=vm_clock_ops(vm);
 const struct syle_legacy_dispatch io={vm->memory,&vm->bsp,vm->devices->state,&uart,&pic,
  &vm->tsc,&clock,ISA_HPET_LINE};
 return syle_legacy_dispatch_io(&io,primary_caps,intercept_db,rip,q,len,flags);
}
static bool disk_irq_snapshot(struct lei_snapshot *out,uint32_t *primary){
 return syle_vcpu_irq_snapshot(firmware_vm.bsp.native.resume!=0,
  !firmware_vm.trace_quiet||firmware_vm.bsp.irq_session.owner.pending||firmware_vm.bsp.irq_session.owner.in_service,
  out,primary);
}
static bool disk_pic_before(struct firmware_vm *vm,bool *staged){
 struct syle_pic_io io{};
 io.snapshot=disk_irq_snapshot;
 io.rd=rd;
 io.read_field=disk_read_field;
 io.write=irq_write;
 return syle_pic_before(&vm->bsp,vm->devices->state,&io,staged,syle_pic_entry_ok(&vm->bsp,vm->devices->state,0));
}
static bool disk_pic_after(struct firmware_vm *vm,bool proven,uint32_t reason,uint32_t vector,bool *receipt){
 struct syle_pic_io io{};
 io.write=irq_write;
 return syle_pic_after(&vm->bsp,vm->devices->state,&io,proven,reason,vector,receipt,syle_mach_active_profile()->persistent);
}
static bool disk_input(void){
 if(!firmware_vm.bsp.legacy_pic.active)return console_poll();
 if(firmware_vm.devices->state->legacy.uart.uart.rc)return true;
 uint8_t status;__asm__ volatile("inb %1,%0":"=a"(status):"Nd"((uint16_t)0x3fd));
 if(status==255||(status&0x1e))return false;
 if(status&1){uint8_t b;bool accepted;__asm__ volatile("inb %1,%0":"=a"(b):"Nd"((uint16_t)0x3f8));if(!lpd_send(&firmware_vm.devices->state->legacy,b,&accepted)||!accepted)return false;}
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
 return firmware_irq_line(static_cast<struct firmware_vm *>(ctx),5,level);
}
#endif
static bool persistent_irq(struct firmware_vm *vm,bool level){
 return syle_persistent_irq(vm->devices->state->legacy_ready,&vm->devices->state->legacy.master,level,vm,
#ifdef SYLE_WINDOWS_GUEST
                           persistent_ioapic_irq5,
#else
                           0,
#endif
                           pm04_level5);
}
#ifdef SYLE_BOOT_PERF
static void persistent_job(void*);
static bool persistent_drain(struct firmware_vm *vm){return syle_persistent_drain(vm,persistent_job);}
#endif
static struct syle_persistent_platform_io persistent_platform_callbacks(struct firmware_vm *vm){
 struct syle_persistent_platform_io r{};
 r.vm=vm;r.io_fetch=io_instruction_fetch;r.vmread=rd;r.vmwrite=irq_write;
#ifdef SYLE_BOOT_PERF
 r.drain=persistent_drain;
#endif
 return r;
}
static bool persistent_cpu_reset(struct firmware_vm *vm,uint64_t *regs,uint64_t rip,uint64_t q,unsigned len){
 const struct syle_persistent_platform_io io=persistent_platform_callbacks(vm);
 return syle_persistent_cpu_reset(&vm->platform_control,&vm->devices->backing,regs,rip,q,len,&io);
}
static bool persistent_reset(uint64_t rip,uint64_t q,unsigned len){
 return persistent_cpu_reset(&firmware_vm,firmware_vm.bsp.native.gpr,rip,q,len);
}
static bool persistent_cpu_config_probe(struct firmware_vm *vm,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 const struct syle_persistent_platform_io io=persistent_platform_callbacks(vm);
 return syle_persistent_cpu_config_probe(&vm->platform_control,&vm->devices->backing,g,rip,q,len,&io);
}
static bool persistent_config_probe(uint64_t rip,uint64_t q,unsigned len){
 return irq_identity()&&persistent_cpu_config_probe(&firmware_vm,firmware_vm.bsp.native.gpr,rip,q,len);
}
extern "C" {
#include "../../hvpp/vm/vcpu/firmware_gp_policy.h"
}
#include "../../hvpp/vm/exception_handler.h"
#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_NESTED_VMX)
static bool firmware_inject_gp(struct firmware_vcpu_execution *vcpu,uint64_t flags){
 return syle_exception_inject_gp(&vcpu->gp,vcpu->legacy_pic.runtime.inflight,vcpu->irq_window.armed,
                                 vcpu->legacy_pic.window,flags,0,rd_ctx,pic_write);
}
#endif
#ifndef SYLE_WINDOWS_GUEST
static bool firmware_inject_strict_gp(struct firmware_vm *vm,uint64_t rip,unsigned len){
 struct fbg_exit e{};e.rip=rip;struct fmm_memory m{};m.memory=vm->memory;uint64_t ar,cs,v;
 const uint32_t zero[]={0x4016,0x4018,0x401a,0x4824,0x4826,0x6822};
 if(len!=2||(uint32_t)vm->bsp.native.gpr[2]!=0xce||!irq_identity()||!vm->bsp.legacy_pic.active||
 vm->bsp.legacy_pic.runtime.inflight||vm->bsp.legacy_pic.runtime.irq.event.phase!=LEI_IDLE||vm->devices->state->legacy.master.reserved.serial||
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
 struct syle_exception_entry_state st{};
 st.gp=&vm->bsp.gp;
#ifdef SYLE_DEBUG_L1_PF
 st.debug_pf=&vm->bsp.debug_pf;
#else
 st.debug_pf=NULL;
#endif
 st.irq_identity_ok=true;
 st.pic_inflight=vm->bsp.legacy_pic.runtime.inflight;
 st.pic_event_active=vm->bsp.legacy_pic.runtime.irq.event.phase!=LEI_IDLE;
 st.pic_reserved_serial=vm->devices->state->legacy.master.reserved.serial!=0;
 st.pic_window=vm->bsp.legacy_pic.window;
 st.irq_window_armed=vm->bsp.irq_window.armed;
 if(st.gp->pending&&!st.gp->failed&&!st.gp->busy&&(!st.debug_pf||!st.debug_pf->pending))
  st.irq_identity_ok=irq_identity();
 return syle_exception_entry(&st,0,rd_ctx);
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
extern "C" {
#include "../pci_passthrough.h"
}
extern "C" uint64_t krnl_boot_acpi_rsdp(void);
static void pci_pt_deliver_pending(void);
#endif

#endif /* SYLE_HV_RUNTIME_PLATFORM_DEVICES_HPP */
