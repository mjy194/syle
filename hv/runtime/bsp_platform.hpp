#ifndef SYLE_HV_RUNTIME_BSP_PLATFORM_HPP
#define SYLE_HV_RUNTIME_BSP_PLATFORM_HPP

/* BSP native exit adapters, device exit_context wiring, and round driver callbacks. */

#ifdef SYLE_FIRMWARE_PERSISTENT
#ifdef SYLE_WINDOWS_GUEST
static void pci_pt_msi_cb(void *c,const char *src,uint8_t vec,uint8_t dest){
 (void)c;(void)src;(void)vec;(void)dest;
 perf_queue(src,vec,dest);
}
#ifdef SYLE_GUEST_SMP
static struct guest_apic *pci_pt_ap_apic_cb(void *c,unsigned dest){
 (void)c;return &firmware_vm.aps[dest-1].execution.lapic;
}
static void pci_pt_ap_runnable_cb(void *c,unsigned dest){
 (void)c;firmware_vm.aps[dest-1].runnable=true;
}
#endif
#endif
static void pci_pt_deliver_pending(void){
#ifdef SYLE_WINDOWS_GUEST
 struct syle_girq_pci_pt_ops ops{};
 ops.interrupts_active=firmware_vm.interrupts.active;
 ops.cpu_count=FW_CPU_COUNT;
 ops.bsp_apic=&firmware_vm.bsp.lapic;
 ops.take_irq=pci_pt_take_irq;
 ops.on_bsp_msi=pci_pt_msi_cb;
#ifdef SYLE_GUEST_SMP
 ops.has_smp_aps=true;
 ops.ap_apic=pci_pt_ap_apic_cb;
 ops.mark_ap_runnable=pci_pt_ap_runnable_cb;
#endif
 syle_girq_deliver_pci_pt(&ops);
#endif
}
#endif
#if defined(SYLE_FIRMWARE_CONSOLE) && defined(SYLE_FIRMWARE_DISK)
/* These adapters own pre-effect event/debug admission and RF/shadow/RIP
 * retirement. Other ports retain the legacy dispatcher gate. The caller has
 * already checked exit vectoring and CPL; each adapter checks the instruction. */
static bool dispatch_retiring_io(uint64_t rip,uint64_t q,uint64_t len,bool *handled){
 struct syle_retiring_io_ops ops{};
 ops.probe=persistent_config_probe;
 ops.reset=persistent_reset;
 ops.port=disk_port;
 ops.disk=disk_dispatch;
#ifdef SYLE_WINDOWS_GUEST
 ops.ps2=true;
#endif
 return syle_retiring_io(&firmware_vm,rip,q,len,handled,&ops);
}
#endif
/* Platform admission shared by registered handlers and the remaining fallback. */
#ifdef SYLE_DEBUG_L1_PF
static bool bsp_debug_pf_admit(uint64_t q){return debug_pf_exit(0,&firmware_vm.bsp,q);}
#endif
extern "C" bool syle_bsp_native_exit_admit(uint64_t reason,struct firmware_exit_frame *out,bool *handled){
 struct syle_exit_admission ops{};
 ops.irq_ready=firmware_vm.bsp.irq_session.ready;
 ops.read=traced_rd;
 ops.raw_read=rd;
 ops.trace_text=log_text;
 ops.trace_hex=log_hex;
#ifdef SYLE_FIRMWARE_DISK
 ops.disk=true;
 ops.user_identity=disk_cs_identity;
#endif
#ifdef SYLE_WINDOWS_GUEST
 ops.windows=true;
 ops.user32=x86_flat_user32_cs;
 ops.win_irq=win_irq_active;
#endif
#ifdef SYLE_DEBUG_L1_PF
 ops.debug_pf=firmware_vm.bsp.debug_pf.armed?bsp_debug_pf_admit:NULL;
#endif
 return syle_firmware_exit_admit(reason,out,handled,&ops);
}
extern "C" bool syle_bsp_native_timer_exit(const struct firmware_exit_frame *f){
 return syle_firmware_timer(f,traced_rd,
#ifdef SYLE_FIRMWARE_DISK
 fboot_preemption_resume,
#else
 fpr_resume,
#endif
 log_text,log_hex);
}
static inline bool firmware_instruction_admit(uint64_t reason,const struct firmware_exit_frame *f){
 return syle_firmware_instruction_admit(reason,f,log_text);
}
static bool firmware_tsc_exit(uint64_t reason,const struct firmware_exit_frame *f){
 return syle_bsp_native_tsc(&firmware_vm,reason,f);
}
static bool bsp_msr_platform_id(const struct cpu_instruction *insn,const struct firmware_exit_frame *f){
 const uint64_t rip=insn->rip,len=insn->length,reason=insn->reason,cs=f->cs;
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
#ifdef SYLE_WINDOWS_GUEST
static int bsp_profile_pmu_cb(void *c,uint32_t id,bool write,uint64_t *value){
 (void)c;enum gpm_result r=gpm_guest_msr(&firmware_vm.bsp.native.pmu,firmware_vm.bsp.native.pmu_available,id,write,value);
 return r==GPM_UNKNOWN?0:(r==GPM_OK?1:-1);
}
static bool bsp_profile_pat_cb(uint64_t value){return win_types(value,true);}
static int bsp_profile_model_cb(void *c,uint32_t id,bool write,uint64_t *value,bool *mtrr_dirty){
 (void)c;bool enabled=(firmware_vm.memory->win_msrs.default_type&0x800)!=0;
 enum win_msr_result r=win_model_msr(&firmware_vm.memory->win_msrs,id,write,value);
 *mtrr_dirty=enabled||((firmware_vm.memory->win_msrs.default_type&0x800)!=0);
 return r==WIN_MSR_UNKNOWN?0:(r==WIN_MSR_VALID?1:-1);
}
static bool bsp_profile_refresh_cb(void *c){
 (void)c;
 return fwm_update_types(firmware_vm.memory)&&FW_SHARED_INVEPT()
#ifdef SYLE_NESTED_VMX
  &&(!firmware_vm.nested_enabled||nested_reset_ram_types())
#endif
  ;
}
static bool bsp_profile_gp_cb(void *c,uint64_t flags){(void)c;return firmware_inject_gp(&firmware_vm.bsp,flags);}
static int bsp_profile_msr(uint64_t reason,const struct firmware_exit_frame *f){
 struct syle_bsp_profile_msr_ops ops{};
 ops.pmu_msr=bsp_profile_pmu_cb;
 ops.pat_types_valid=bsp_profile_pat_cb;
 ops.model_msr=bsp_profile_model_cb;
 ops.refresh_mtrr_types=bsp_profile_refresh_cb;
 ops.rd=rd;
 ops.wr=wr;
 ops.inject_gp=bsp_profile_gp_cb;
 return syle_bsp_profile_msr(reason,f,firmware_vm.bsp.native.gpr,&ops);
}
#else
#ifdef SYLE_FIRMWARE_DISK
static bool bsp_strict_gp(uint64_t rip,unsigned len){return firmware_inject_strict_gp(&firmware_vm,rip,len);}
#endif
#endif
#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_NESTED_VMX)
static bool bsp_msr_gp(uint64_t flags){return firmware_inject_gp(&firmware_vm.bsp,flags);}
#endif
static bool firmware_msr_exit(uint64_t reason,const struct firmware_exit_frame *f){
 struct syle_msr_ops ops{};
 ops.gpr=firmware_vm.bsp.native.gpr;
 ops.mode=&firmware_vm.bsp.mode;
 ops.apic=&firmware_vm.bsp.firmware_apic.device;
 ops.apic_failed=&firmware_vm.bsp.firmware_apic.failed;
 ops.tsc=&firmware_vm.tsc;
 ops.write=wr;
 ops.commit_failed=mode_commit_failed;
 ops.efer_allowed=fcp_efer_allowed;
 ops.mode_write=de_mode_write;
 ops.commit=commit_mode;
 ops.platform_id=bsp_msr_platform_id;
 ops.apic_base=fag_base;
 ops.tsc_exit=firmware_tsc_exit;
 ops.log=log_text;
#ifdef SYLE_FIRMWARE_DISK
 ops.disk=true;
 ops.linux_support=disk_linux_msr_supported;
 ops.linux_msr=disk_gs_msr;
#ifdef SYLE_NESTED_VMX
 ops.nested_support=vmx_nested_msr_supported;
 ops.nested_read=firmware_vm.nested_enabled?nested_read_msr:NULL;
#endif
#ifdef SYLE_WINDOWS_GUEST
 ops.profile_msr=bsp_profile_msr;
#else
 ops.strict_gp=bsp_strict_gp;
#endif
#endif
#ifdef SYLE_WINDOWS_GUEST
 ops.gp_allowed=true;
 ops.inject_gp=bsp_msr_gp;
 ops.next_ip=x86_flat_user_next_ip;
 ops.clear_nxe_check=(cpu.extended_edx&(1u<<20))!=0;
#elif defined(SYLE_NESTED_VMX)
 ops.gp_allowed=firmware_vm.nested_enabled&&firmware_vm.bsp.legacy_pic.active&&
 !firmware_vm.bsp.irq_session.active_attempt&&!firmware_vm.bsp.halt.halted;
 ops.inject_gp=bsp_msr_gp;
#endif
 return syle_msr_exit(reason,f,&ops);
}
extern "C" bool syle_bsp_native_rdmsr_exit(const struct firmware_exit_frame *f){return firmware_msr_exit(31,f);}
extern "C" bool syle_bsp_native_wrmsr_exit(const struct firmware_exit_frame *f){return firmware_msr_exit(32,f);}
extern "C" bool syle_bsp_native_cr_exit(const struct firmware_exit_frame *f){
 struct syle_cr_ops ops{};
#ifdef SYLE_WINDOWS_GUEST
 ops.windows=true;
 ops.next_ip=x86_flat_user_next_ip;
#endif
 ops.native_paging=firmware_vm.bsp.native_paging;
 ops.irq_ready=firmware_vm.bsp.irq_session.ready;
 ops.irq_in_service=firmware_vm.bsp.irq_session.owner.in_service;
 ops.irq_pending=firmware_vm.bsp.irq_session.owner.pending;
 ops.cr0_fixed0=host_pool.bsp.host.caps.cr0_fixed0;
 ops.cr4_fixed1=host_pool.bsp.host.caps.cr4_fixed1;
 ops.host_edx=cpu.basic_edx;
 ops.cr8=irq_cr8_access;
 ops.encoding=disk_cr_encoding;
 ops.reg_read=reg_read;
 ops.reg_write=reg_write;
 ops.identity=irq_identity;
 ops.boot_encoding=fboot_cr_encoding;
 ops.fetch=io_instruction_fetch;
 ops.diag=io_instruction_diag;
 ops.read=rd;
 ops.write=wr;
 ops.commit_failed=mode_commit_failed;
 ops.mode_write=de_mode_write;
 ops.commit=commit_mode;
 ops.trace_text=log_text;
 ops.trace_hex=log_hex;
 return syle_cr_exit(&firmware_vm.bsp.mode,f,&ops);
}
#ifdef SYLE_FIRMWARE_CONSOLE
#endif
static bool bsp_pio_handle(enum syle_uefi_port route,const struct firmware_exit_frame *f,unsigned port){
 const uint64_t rip=f->rip,q=f->q,flags=f->flags;
 (void)port;
 const unsigned len=(unsigned)f->len;
 (void)flags;
 switch(route){
#if defined(SYLE_FIRMWARE_CONSOLE) && defined(SYLE_FIRMWARE_DISK)
 case SYLE_UEFI_ISA:{
  bool intercept_db=true;
#ifdef SYLE_WINDOWS_GUEST
  intercept_db=!win_irq_active();
#endif
  return disk_legacy_io(&firmware_vm,host_pool.bsp.host.caps.primary,intercept_db,rip,q,len,flags);
 }
 case SYLE_UEFI_PIT2:return disk_pit2_io(rip,q,len);
#endif
#ifdef SYLE_FIRMWARE_CONSOLE
 case SYLE_UEFI_CONSOLE:return console_dispatch(rip,q,len);
#endif
 default:return false;
 }
}
extern "C" bool syle_bsp_native_io_exit(const struct firmware_exit_frame *f){
 const struct syle_bus_bsp_piix piix=firmware_piix(firmware_vm.bsp.native.gpr);
 struct syle_dev_exit_dynamic dyn{};
 dyn.vm=firmware_vm.vm_handle;
 dyn.gpr=firmware_vm.bsp.native.gpr;
 dyn.piix=&piix;
 dyn.pci_address=firmware_vm.devices->state->pci.pci.address;
 dyn.pic_active=firmware_vm.bsp.legacy_pic.active;
 dyn.irq_ready=firmware_vm.bsp.irq_session.ready;
 dyn.irq_masked=firmware_vm.bsp.irq_session.owner.masked;
#ifdef SYLE_WINDOWS_GUEST
 dyn.ps2_observe=ps2_observe();
 dyn.rtc_calendar=firmware_vm.interrupts.active;
#endif
 return syle_dev_exit_bsp_pio(&firmware_dev_ctx,f,&dyn);
}
static struct syle_uefi_legacy_mmio bsp_legacy_mmio(void){
 struct syle_uefi_legacy_mmio _ret{};
 _ret.cpu=&firmware_vm.bsp;
 _ret.rom=&firmware_vm.rom;
 _ret.pic=&firmware_vm.devices->state->pic;
 _ret.caps=host_pool.bsp.host.caps.ept;
#ifdef SYLE_FIRMWARE_HALT
 _ret.halt_observation=true;
#endif
#ifdef SYLE_FIRMWARE_CODE_ROM
 _ret.code_region=&firmware_vm.memory->layout.code;
#endif
 _ret.vars_region=&firmware_vm.memory->layout.vars;
 _ret.clock_sync=clock_sync;
 _ret.instruction_diag=io_instruction_diag;
 _ret.id_diag=apic_id_diagnose;
 _ret.lvt_diag=irq_lvt_diagnose;
 _ret.commit_failed=mode_commit_failed;
 _ret.dirty_admit=dirty_admit;
 _ret.sample=cache_sample;
 _ret.dirty_cas=syle_vmem_dirty_cas;
 _ret.accessed_cas=syle_vmem_accessed_cas;
 _ret.pic_write=pic_write;
 _ret.irq_write=irq_write;
 _ret.irq_identity=irq_identity;
 _ret.observation_ok=syle_diag_ok;
 _ret.trace=log_text;
 _ret.number=log_hex;
 return _ret;
}
static bool bsp_mmio_query(uint32_t *ecx,uint32_t *edx){
 struct fcp_result r;
 if(!fcats_query(&cpu,tsc_source_ready(),1,0,&r))return false;
 *ecx=r.c;*edx=r.d;
 return true;
}
static void firmware_init_dev_context(void){
 const struct syle_mach_profile *profile=syle_mach_active_profile();
 static struct syle_uefi_legacy_mmio legacy_store;
 legacy_store=bsp_legacy_mmio();
#ifdef SYLE_FIRMWARE_CONSOLE
 static struct syle_console_io console_store;
 console_store=firmware_console_io();
#endif
#ifdef SYLE_GUEST_SMP
 static struct syle_uart_io uart_store;
 uart_store=(struct syle_uart_io){&firmware_vm,isa_fetch,rd,irq_write,console_live_byte};
#endif
#ifdef SYLE_WINDOWS_GUEST
 static struct ps2_controller_ops ps2_store;
 ps2_store=syle_ps2_host_ops(0,ps2_clear_irqs);
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
 static struct syle_pci_pt_access_io pt_io_store;
 pt_io_store=firmware_pci_pt_io();
 static struct syle_bus_pt_cfg pt_cfg_store;
 pt_cfg_store=(struct syle_bus_pt_cfg){firmware_vm.memory,0,io_instruction_fetch,pci_pt_config,fw_memory_synchronize,pic_write};
#endif
 struct syle_dev_exit_static cfg{};
 cfg.devices=firmware_vm.devices->state;
 cfg.memory=firmware_vm.memory;
 cfg.bsp=&firmware_vm.bsp;
 cfg.elcr=firmware_vm.smp.elcr;
 cfg.legacy_mmio=&legacy_store;
#ifdef SYLE_GUEST_SMP
 cfg.smp_state=&firmware_vm.smp;
 cfg.uart=&uart_store;
 cfg.legacy_write=irq_write;
 cfg.ap_fetch=firmware_ap_pio_fetch;
 cfg.ap_scalar=firmware_ap_pio_scalar;
 cfg.ap_disk_port=firmware_ap_disk_port;
 cfg.ap_device=firmware_ap_pio_device;
 cfg.icr_mmio=firmware_icr;
 cfg.lapic_mmio=linux_bsp_mmio;
 cfg.imcr={&firmware_vm.smp.imcr_index,&firmware_vm.smp.imcr,0,ap_rt_io_fetch,ap_rt_vmwrite};

  cfg.ap_mmio.decode_apic=firmware_apic_mov;
  cfg.ap_mmio.lookup=firmware_lapic;
  cfg.ap_mmio.delivered=ap_ipi_delivered;
  cfg.ap_mmio.svr_changes=&firmware_vm.smp.svr_changes;
  cfg.ap_mmio.cpu_count=FW_CPU_COUNT;
  cfg.ap_mmio.allow_nmi=profile->win_guest_policy;
  cfg.ap_mmio.advanced_ept=!!(host_pool.bsp.host.caps.ept&(UINT64_C(1)<<22));
#ifdef SYLE_WINDOWS_GUEST
  cfg.ap_mmio.eoi=ap_lapic_eoi;
#endif
#if defined(SYLE_TRACE_L2_CLOCK) || defined(SYLE_TRACE_L1_LATENCY)
  cfg.ap_mmio.timer_trace=ap_lapic_trace;
#endif

#endif
#ifdef SYLE_FIRMWARE_CONSOLE
 cfg.console=true;
 cfg.console_io=&console_store;
#endif
#if defined(SYLE_FIRMWARE_CONSOLE) && defined(SYLE_FIRMWARE_DISK)
 cfg.retiring=dispatch_retiring_io;
 cfg.disk=true;
#endif
#ifdef SYLE_FIRMWARE_DISK
 cfg.tick_legacy=true;
 cfg.irq_line=ISA_HPET_LINE;
#endif
#ifdef SYLE_WINDOWS_GUEST
 cfg.ps2_ops=&ps2_store;
 cfg.reset=true;
 cfg.pit2=true;
 cfg.rtc=true;
 cfg.irq_handoff=win_irq_handoff;
 cfg.irq_mmio=win_irq_mmio;
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
 cfg.passthrough=true;
 cfg.pt_io=&pt_io_store;
 cfg.pt_cfg_template=&pt_cfg_store;
 cfg.pt_failure=&pci_pt_failure;
 cfg.pt_address=pci_pt_address;
#ifdef SYLE_GUEST_SMP
 cfg.ap_pt_port=firmware_ap_passthrough_port;
#endif
#endif
#if defined(SYLE_GUEST_SMP) || defined(SYLE_WINDOWS_GUEST)
 cfg.decode_mov=firmware_device_mov;
 cfg.pic_write=pic_write;
 cfg.has_hpet_clock=true;
#endif
 cfg.read=rd;
 cfg.traced_rd=traced_rd;
 cfg.write=wr;
 cfg.irq_identity=irq_identity;
 cfg.bsp_handle=bsp_pio_handle;
 cfg.cpu_query=bsp_mmio_query;
 cfg.trace=log_text;
 cfg.number=log_hex;
 cfg.ept_caps=host_pool.bsp.host.caps.ept;
 cfg.smp=profile->guest_smp;
 cfg.ps2=profile->win_guest_policy;
 cfg.fwcfg_info=!!(host_pool.bsp.host.basic&(UINT64_C(1)<<54));
 syle_dev_exit_context_reset(&firmware_dev_ctx);
 if(!syle_dev_exit_context_init(&firmware_dev_ctx,&cfg))fatal();
}
extern "C" bool syle_bsp_native_mmio_exit(const struct firmware_exit_frame *f){
#if defined(SYLE_GUEST_SMP) || defined(SYLE_WINDOWS_GUEST)
 const struct syle_hpet_clock_io clock=firmware_hpet_clock(&firmware_vm);
#endif
 struct syle_dev_exit_dynamic dyn{};
 dyn.vm=firmware_vm.vm_handle;
 dyn.gpr=firmware_vm.bsp.native.gpr;
 dyn.legacy_pic_quiet=!firmware_vm.bsp.firmware_apic.device.lint0_extint_deasserted||flq_pic_quiet(&firmware_vm.devices->state->pic);
#if defined(SYLE_GUEST_SMP) || defined(SYLE_WINDOWS_GUEST)
 dyn.clock=&clock;
#endif
#ifdef SYLE_GUEST_SMP
 dyn.handoff=&firmware_vm.smp.handoff;
#endif
 return syle_dev_exit_bsp_mmio(&firmware_dev_ctx,f,&dyn);
}
static bool bsp_query_cpuid(uint32_t leaf,uint32_t sub,struct fcp_result *r){
 return fcats_query(&cpu,tsc_source_ready(),leaf,sub,r);
}
#if defined(SYLE_GUEST_SMP) && defined(SYLE_TRACE_L1_LATENCY)
static bool bsp_trace_cpuid(uint32_t leaf,uint32_t sub,struct fcp_result *r){return l1_latency_cpuid(0,leaf,sub,r);}
#endif
extern "C" struct syle_bsp_native_state syle_bsp_get_native_state(const struct firmware_vm *vm){
 const struct syle_mach_profile *build=syle_mach_active_profile();
 (void)vm;
 const bool nested=
#if defined(SYLE_FIRMWARE_DISK) && defined(SYLE_NESTED_VMX)
  vm->nested_enabled;
#else
  false;
#endif
 const struct syle_vm_profile profile=SYLE_VM_PROFILE_INIT_FROM_MACH(build,FW_CPU_COUNT,nested);
 struct syle_bsp_native_state _ret{};
 _ret.profile=profile;
 _ret.domain=host_pool.bsp.host.vmcs.page;
 _ret.ept_caps=host_pool.bsp.host.caps.ept;
 _ret.clock_cpu=clock_source.properties.cpu;
 _ret.cpu_count=FW_CPU_COUNT;
#ifdef SYLE_FIRMWARE_PAUSE
 _ret.pause=true;
#endif
#ifdef SYLE_FIRMWARE_HALT
 _ret.halt=true;
 _ret.halt_supported=halt_supported;
#ifdef SYLE_BOOT_PERF
 _ret.observe_halt=true;
#endif
#endif
#ifdef SYLE_FIRMWARE_DISK
 _ret.disk=true;
#endif
#if defined(SYLE_FIRMWARE_DISK) && defined(SYLE_NESTED_VMX)
 _ret.nested=vm->nested_enabled;
#endif
#if defined(SYLE_GUEST_SMP) && defined(SYLE_TRACE_L1_LATENCY)
 _ret.trace_cpuid=true;
#endif
#ifdef SYLE_WINDOWS_GUEST
 _ret.identity=&win_identity;
 _ret.scaled_tsc=win_bsp_tsc.sequence!=0;
#ifdef SYLE_FIRMWARE_DISK
 _ret.inject_gp=true;
#endif
#endif
 return _ret;
}
extern "C" size_t syle_bsp_native_fetch(uint64_t rip,uint8_t *bytes){return io_instruction_fetch(rip,bytes);}
extern "C" bool syle_bsp_native_cpuid(uint32_t leaf,uint32_t sub,struct fcp_result *out){return bsp_query_cpuid(leaf,sub,out);}
extern "C" bool syle_bsp_native_trace_cpuid(uint32_t leaf,uint32_t sub,struct fcp_result *out){
#if defined(SYLE_GUEST_SMP) && defined(SYLE_TRACE_L1_LATENCY)
 return bsp_trace_cpuid(leaf,sub,out);
#else
 (void)leaf;(void)sub;(void)out;return false;
#endif
}
extern "C" bool syle_bsp_native_quiescent(void){return dirty_admit();}
extern "C" bool syle_bsp_native_tsc_ready(void){return tsc_source_ready();}
extern "C" bool syle_bsp_native_debug_gate(struct fcmd_gate *gate){return de_gate(gate);}
extern "C" bool syle_bsp_native_commit_failed(void){return mode_commit_failed();}
extern "C" bool syle_bsp_native_wbinvd_exit(const struct firmware_exit_frame *f){
 if(!firmware_instruction_admit(54,f))return false;
 const bool direct_fast_path=syle_mach_active_profile()->win_guest_policy;
 struct syle_bsp_wbinvd_ops ops{};
 ops.direct_fast_path=direct_fast_path;
 ops.cache_allowed=!direct_fast_path&&fwb_cache_allowed();
 ops.host_secondary_caps=host_pool.bsp.host.caps.secondary;
 ops.read_field=rd;
 ops.read_ctx=rd_ctx;
 ops.write_ctx=pic_write;
 ops.diag_rip=io_instruction_diag;
 ops.fetch=io_instruction_fetch;
 ops.sample=cache_sample;
 ops.maintain=cache_maintain;
 return syle_bsp_wbinvd_exit(&firmware_vm.bsp.cache,&firmware_vm.bsp.cache_attempted,f,&ops);
}
#ifdef SYLE_FIRMWARE_PERSISTENT
static void firmware_service_external_irq(void){
 __asm__ volatile("sti; nop; cli":::"memory");
 pci_pt_deliver_pending();
}
#endif
/* These exits have no instruction to retire. Entry receipts are settled before dispatch. */
extern "C" enum vm_exit_action syle_bsp_native_async(void *ctx,const struct vm_exit_info *info,uint32_t reason){
 struct syle_async_exit_ops ops{};
#ifdef SYLE_FIRMWARE_DISK
 ops.disk=true;
 ops.read=disk_read_field;
 ops.write=irq_write;
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
 ops.persistent=true;
 ops.peripheral_active=pci_pt_active;
 ops.service_irq=firmware_service_external_irq;
#endif
#ifdef SYLE_WINDOWS_GUEST
 ops.tpr=true;
#ifdef SYLE_TRACE_E1_CR8
 ops.monitor=true;
#endif
#endif
 return syle_async_exit(&firmware_vm,ctx,&firmware_vm.bsp,info,reason,&ops);
}
extern "C" enum vm_exit_action syle_ap_native_dispatch(void *ctx,const struct vm_exit_info *info){
#ifdef SYLE_GUEST_SMP
 return firmware_ap_dispatch_cb(ctx,info,firmware_ap_instruction_route);
#else
 (void)ctx;(void)info;
 return VM_EXIT_FAULT;
#endif
}
extern "C" uint64_t syle_bsp_dispatch_trace_begin(uint64_t reason){
#ifdef SYLE_WINDOWS_GUEST
 return win_profile_start(reason);
#else
 (void)reason;return 0;
#endif
}
extern "C" void syle_bsp_dispatch_trace_finish(uint64_t reason,uint64_t start,bool ok){
 (void)reason;(void)start;(void)ok;
#ifdef SYLE_FIRMWARE_PERSISTENT
 if(!ok&&reason==48){
  struct fmm_memory m{};m.memory=firmware_vm.memory;
  struct fat_exit e{};e.reason=48;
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
}
#define fmg_observed (firmware_vm.observed_exits)
static uint64_t fmg_reason;
static bool fmg_io_failed;
static int fmg_failed_step(struct firmware_vm *,unsigned);
static bool fmg_read_current_vmcs(uint64_t *current){
 unsigned char bad;
 __asm__ volatile("vmptrst %1;setna %0":"=qm"(bad),"=m"(*current)::"cc","memory");
 return !bad;
}
static bool fmg_switch_vmcs(uint64_t from,uint64_t to){return FW_SWITCH(from,to);}
static bool fmg_quiescent(void){return FW_QUIESCENT();}
#if defined(SYLE_HOST_PARALLEL)
static const struct lvh_context *fmg_ap_host(unsigned id){return &host_pool.aps[id-1].session.host;}
#endif
static struct syle_machine_host fmg_machine_host(void){
 struct syle_machine_host _ret{};
 _ret.bsp=&host_pool.bsp.host;
 _ret.bsp_ops=&host_pool.bsp.ops;
 _ret.bsp_backend=&host_pool.bsp.backend;
 _ret.cpus=syle_mach_active_profile()->guest_smp?FW_CPU_COUNT:1;
 _ret.memory_layout_size=sizeof(struct firmware_memory);
 _ret.disk_layout_size=sizeof(firmware_disk_device);
 _ret.rsp=(uintptr_t)(fallback_stack+sizeof fallback_stack);
 _ret.rip=(uintptr_t)fallback;
 _ret.resources_ready=host_pool.resources.resources_ready;
 _ret.safe=safe;
 _ret.switch_vmcs=fmg_switch_vmcs;
 _ret.read=rd;
 _ret.current_vmcs=fmg_read_current_vmcs;
 _ret.quiescent=fmg_quiescent;
 _ret.fatal=fatal;
 _ret.log=log_text;
 _ret.number=log_hex;
#ifdef SYLE_HOST_PARALLEL
 _ret.lanes=FMP_HOST_CPUS;
 _ret.ap_host=fmg_ap_host;
#endif
 return _ret;
}
#ifdef SYLE_FIRMWARE_PERSISTENT
static bool fmg_attach_passthrough(struct firmware_vm *vm){
 if(pci_pt_init(krnl_boot_acpi_rsdp(),vm->memory,host_pool.bsp.backend.apic_id)){
  log_text("[5/6] VTD: PCIe passthrough enabled for devices listed above\n");
  return true;
 }
 return !pci_pt_active();
}
#endif
static bool fmg_build_runtime(struct firmware_vm *vm){
 struct syle_machine_assembly machine{};
 machine.host=fmg_machine_host();
 machine.clock=&clock_source;
 machine.memory_ops=&memory_ops;
 machine.rom=firmware_probe_start;
 machine.vars=firmware_vars_start;
 machine.rom_size=(size_t)(firmware_probe_end-firmware_probe_start);
 machine.vars_size=(size_t)(firmware_vars_end-firmware_vars_start);
 machine.cpu_init=cpu_init;
 machine.clock_init=clock_init;
 machine.bind_arch=bind_vcpu_architecture;
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_WINDOWS_GUEST)
 machine.retain=win_warm_restart;
#endif
#ifdef SYLE_HOST_PARALLEL
 machine.open_lanes=true;
#endif
#ifdef SYLE_NESTED_VMX
 machine.nested_bind=nested_firmware_bind_ops;
#endif
#ifdef SYLE_FIRMWARE_DISK
 machine.seed=disk_bytes;
 machine.seed_size=disk_size;
 machine.legacy_init=disk_legacy_init;
 machine.disk_init=disk_transport_init;
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
 machine.pt_init=fmg_attach_passthrough;
 machine.has_nvme=pci_pt_has_nvme;
#endif
#ifdef SYLE_FIRMWARE_HALT
 machine.halt_supported=&halt_supported;
#endif
#ifdef SYLE_BOOT_PERF
 machine.mark_early=perf_early_mark;
#endif
 machine.observed=&fmg_observed;
 if(!syle_machine_prepare_runtime(vm,&machine))return false;
 firmware_init_dev_context();
 return true;
}
extern "C" bool syle_round_begin(struct firmware_vm *context){
 if(context!=&firmware_vm)return false;
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
 if(++win_slice==0)return false;
#endif
 return true;
}
extern "C" bool syle_round_service_devices(struct firmware_vm *ctx){
#ifdef SYLE_BOOT_PERF
 return syle_persistent_service(ctx,persistent_job);
#else
 (void)ctx;return true;
#endif
}
extern "C" bool syle_round_peer_backoff(struct firmware_vm *vm,unsigned id){
#if defined(SYLE_GUEST_SMP) && defined(SYLE_NESTED_VMX) && NESTED_L1_CPUS > 2
 if(vm->nested_enabled&&vm->nested[id].pause_backoff){
  vm->nested[id].pause_backoff--;
  return true;
 }
#else
 (void)vm;(void)id;
#endif
 return false;
}
extern "C" struct syle_uefi_peer_state syle_round_peer_state(const struct firmware_vm *vm,unsigned id){
 struct syle_uefi_peer_state state={};
#if defined(SYLE_GUEST_SMP) && defined(SYLE_NESTED_VMX)
 if(vm->nested_enabled){
  state.suspended=vm->nested[id].entry.suspended;
  state.halted=vm->nested[id].entry.halted;
  state.halt_if=vm->nested[id].entry.halt_if;
  state.primary_suspended=vm->nested[0].entry.suspended;
 }
#else
 (void)vm;(void)id;
#endif
 return state;
}
extern "C" void syle_round_peer_pmu(struct firmware_ap_cpu *ap){
#if defined(SYLE_GUEST_SMP) && defined(SYLE_WINDOWS_GUEST) && defined(SYLE_NESTED_VMX)
 win_pmu_interrupt(&ap->execution.native,&ap->execution.lapic);
#else
 (void)ap;
#endif
}
extern "C" bool syle_round_step_peer(struct firmware_vm *ctx){
 (void)ctx;
#ifdef SYLE_GUEST_SMP
 return firmware_ap_step();
#else
 return false;
#endif
}
extern "C" struct syle_uefi_round_caps syle_round_capabilities(const struct firmware_vm *vm){
 struct syle_uefi_round_caps caps={};
 (void)vm;
#ifdef SYLE_GUEST_SMP
 caps.count=FW_CPU_COUNT;
#ifdef SYLE_RUNTIME_SMP
 caps.rotate=true;
#endif
#ifdef SYLE_RUNTIME_PARALLEL
 caps.runtime_parallel=true;
 caps.host_cpus=FMP_HOST_CPUS;
#ifdef SYLE_NESTED_VMX
 if(vm->nested_enabled&&caps.count>4&&vm->nested[0].cpu.launched){
  caps.nested_first=true;
  caps.nested_second=vm->nested[1].cpu.launched;
  caps.nested_last=vm->nested[caps.count-1].cpu.launched;
 }
#endif
#elif defined(SYLE_HOST_PARALLEL)
 caps.fixed_parallel=true;
 caps.host_cpus=FMP_HOST_CPUS;
#ifdef SYLE_WINDOWS_GUEST
 caps.group_deferred=true;
#endif
#endif
#endif
#ifdef SYLE_RUNTIME_SMP
 caps.runtime_smp=true;
#endif
#if defined(SYLE_GUEST_SMP) && defined(SYLE_NESTED_VMX)
 caps.nested_suspended=vm->nested_enabled&&vm->nested_current->entry.suspended;
#endif
#ifdef SYLE_WINDOWS_GUEST
 caps.native_irq_policy=true;
 caps.poweroff=vm->devices->state->pci.pm.poweroff;
#ifdef SYLE_HOST_PARALLEL
 caps.immediate_power=true;
#endif
#endif
 caps.io_failed=fmg_io_failed;
 return caps;
}
#if defined(SYLE_NESTED_VMX) || defined(SYLE_GUEST_SMP)
static enum lvs_result fmg_burst_enter_cpu(struct lvs_state *bank,const struct lvs_ops *ops){
#if defined(SYLE_WINDOWS_GUEST) && defined(SYLE_HOST_PARALLEL)
 return win_run(0,bank,ops);
#else
 return firmware_run_cpu(0,0,bank,ops,0,0);
#endif
}
#endif
#include "../../hvpp/vm/bsp_runtime.hpp"
extern "C" bool firmware_bsp_group(enum syle_bsp_schedule mode,__uint128_t peers,enum lvs_result *result){
 (void)mode;(void)peers;(void)result;
#ifdef SYLE_RUNTIME_PARALLEL
 return mode==SYLE_BSP_RUNTIME_GROUP&&fmp_runtime_group(result);
#elif defined(SYLE_HOST_PARALLEL)
 return mode==SYLE_BSP_FIXED_GROUP&&firmware_ap_group(peers,result);
#else
 return false;
#endif
}
extern "C" enum lvs_result firmware_bsp_enter(struct lvs_state *bank,const struct lvs_ops *ops){
#if defined(SYLE_NESTED_VMX) || defined(SYLE_GUEST_SMP)
 return fmg_burst_enter_cpu(bank,ops);
#else
 return firmware_run_cpu(0,0,bank,ops,0,0);
#endif
}
extern "C" bool firmware_bsp_nested_ready(const struct firmware_vm *vm){
#ifdef SYLE_NESTED_VMX
 return vm->nested_enabled&&vm->nested_current->vmcs.active;
#else
 (void)vm;return false;
#endif
}
extern "C" bool firmware_bsp_exception_after(struct firmware_vm *vm,bool proven,uint32_t reason,uint32_t vector,uint32_t interruption){
#ifdef SYLE_FIRMWARE_DISK
 return firmware_exception_after(vm,proven,reason,vector,interruption);
#else
 (void)vm;(void)proven;(void)reason;(void)vector;(void)interruption;return false;
#endif
}
extern "C" void firmware_bsp_irq_accepted(unsigned vector){
 (void)vector;
#ifdef SYLE_WINDOWS_GUEST
 perf_irq_event("accepted",vector,0,0);
 firmware_vm.interrupts.accepted++;
#endif
}
extern "C" void firmware_bsp_tpr_readback(void){
#ifdef SYLE_WINDOWS_GUEST
 win_tpr_readback("shadow_readback");
#endif
}
extern "C" bool firmware_bsp_pic_after(struct firmware_vm *vm,bool proven,uint32_t reason,uint32_t vector,bool *receipt){
#ifdef SYLE_FIRMWARE_DISK
 return disk_pic_after(vm,proven,reason,vector,receipt);
#else
 (void)vm;(void)proven;(void)reason;(void)vector;(void)receipt;return false;
#endif
}
#if defined(SYLE_GUEST_SMP) && defined(SYLE_NESTED_VMX)
static bool round_nested_clock_cb(void *c){return vm_clock_sync(static_cast<struct firmware_vm *>(c));}
#ifdef SYLE_WINDOWS_GUEST
static bool round_nested_disk_cb(void *c){return disk_tick(static_cast<struct firmware_vm *>(c));}
static bool round_nested_input_cb(void *c){return fmg_input(static_cast<struct firmware_vm *>(c));}
static bool round_nested_ps2_cb(void *c){(void)c;return win_ps2_poll();}
static bool round_nested_bus_cb(void *c){
 return syle_bus_poll_lines(((struct firmware_vm *)c)->devices->state,ioapic_set_irq);
}
static void round_nested_pmu_cb(void *c){
 auto *vm=static_cast<struct firmware_vm *>(c);win_pmu_interrupt(&vm->bsp.native,&vm->bsp.lapic);
}
static bool round_nested_lapic_cb(void *c,uint64_t *now){(void)c;return linux_lapic_poll(0,now);}
static bool round_nested_select_cb(void *c,uint8_t *v){
 return guest_apic_select(&((struct firmware_vm *)c)->bsp.lapic,v);
}
static void round_nested_wait_cb(void *c){(void)c;BSP_BRANCH("nested_wait_irq");}
#endif
#endif
extern "C" bool syle_round_prepare_nested(struct firmware_vm *vm,bool *idle){
#if defined(SYLE_GUEST_SMP) && defined(SYLE_NESTED_VMX)
 struct syle_bsp_round_nested_ops ops{};
 ops.ctx=vm;
 ops.clock_sync=round_nested_clock_cb;
#ifdef SYLE_WINDOWS_GUEST
 ops.poll_guest_devices=true;
 ops.legacy_pic_active=firmware_vm.bsp.legacy_pic.active;
 ops.interrupts_active=firmware_vm.interrupts.active;
 ops.nested_halted=vm->nested_current->entry.halted;
 ops.nested_halt_if=vm->nested_current->entry.halt_if;
 ops.nmi_pending=&vm->bsp.lapic.nmi_pending;
 ops.disk_tick=round_nested_disk_cb;
 ops.managed_input=round_nested_input_cb;
 ops.poll_ps2=round_nested_ps2_cb;
 ops.poll_bus_lines=round_nested_bus_cb;
 ops.poll_pmu=round_nested_pmu_cb;
 ops.poll_lapic=round_nested_lapic_cb;
 ops.select_apic=round_nested_select_cb;
 ops.on_wait_irq=round_nested_wait_cb;
#endif
 return syle_bsp_round_prepare_nested(idle,&ops);
#else
 (void)vm;*idle=false;
 return false;
#endif
}
extern "C" void syle_round_note_nested_entry(struct firmware_vm *vm){
 (void)vm;BSP_BRANCH("nested_resume");
#ifdef SYLE_BOOT_PERF
 syle_diag_nested_run();
#endif
}
extern "C" struct syle_bsp_prepare_caps firmware_bsp_prepare_caps(void){
 struct syle_bsp_prepare_caps _ret{};
 _ret.vmcs=host_pool.bsp.host.vmcs.page;
 _ret.reason=&fmg_reason;
 _ret.primary=host_pool.bsp.host.caps.primary;
 _ret.timer_shift=host_pool.bsp.host.caps.timer_shift;
 _ret.cpu_count=FW_CPU_COUNT;
#ifdef SYLE_FIRMWARE_DISK
 _ret.disk=true;
#endif
#ifdef SYLE_FIRMWARE_HALT
 _ret.halt=true;
#ifdef SYLE_BOOT_PERF
 _ret.observe_halt=true;
#endif
#endif
#ifdef SYLE_FIRMWARE_CONSOLE
 _ret.console=true;
#endif
#ifdef SYLE_GUEST_SMP
 _ret.smp=true;
#ifdef SYLE_NESTED_VMX
 _ret.nested_register=true;
#endif
#endif
#ifdef SYLE_RUNTIME_SMP
 _ret.runtime_smp=true;
#endif
#ifdef SYLE_WINDOWS_GUEST
 _ret.native_profile=true;
#endif
#ifdef SYLE_DEBUG_L1_PF
 _ret.debug_pf=true;
#endif
#ifdef SYLE_RUNTIME_PARALLEL
 _ret.schedule=SYLE_BSP_RUNTIME_GROUP;
#elif defined(SYLE_HOST_PARALLEL)
 _ret.schedule=SYLE_BSP_FIXED_GROUP;
#ifdef SYLE_WINDOWS_GUEST
 _ret.park_for_peers=true;
#endif
#ifdef SYLE_TRACE_E1_CR8
 _ret.force_serial=e1_trace.core.active;
#endif
#endif
 return _ret;
}
extern "C" bool firmware_bsp_tick_disk(struct firmware_vm *vm){(void)vm;return disk_tick(vm);}
extern "C" bool firmware_bsp_debug_admit(struct firmware_vcpu_execution *cpu){
#ifdef SYLE_DEBUG_L1_PF
 if(!debug_pf_control(cpu))return false;
#endif
 struct fcmd_gate entry_debug;
 return !cpu->debug_read.failed&&de_gate(&entry_debug);
}
extern "C" bool firmware_bsp_pic_ready(struct firmware_vm *vm,uint64_t flags){
#ifdef SYLE_FIRMWARE_DISK
 if(vm->bsp.legacy_pic.active)return syle_pic_entry_ok(&vm->bsp,vm->devices->state,flags);
#endif
 return lpic_entry_ok(&vm->devices->state->pic,flags);
}
extern "C" bool firmware_bsp_lint_quiet(const struct firmware_vm *vm){return flq_pic_quiet(&vm->devices->state->pic);}
extern "C" bool firmware_bsp_input(struct firmware_vm *vm){return fmg_input(vm);}
extern "C" bool firmware_bsp_exception_prepare(struct firmware_vm *vm){
#ifdef SYLE_FIRMWARE_DISK
 return firmware_exception_entry(vm);
#else
 (void)vm;return false;
#endif
}
extern "C" bool firmware_bsp_native_irq_prepare(unsigned *vector){
#ifdef SYLE_WINDOWS_GUEST
 return win_irq_before(vector);
#else
 (void)vector;return false;
#endif
}
extern "C" bool firmware_bsp_pic_prepare(struct firmware_vm *vm,bool *staged){
#ifdef SYLE_FIRMWARE_DISK
 return disk_pic_before(vm,staged);
#else
 (void)vm;(void)staged;return false;
#endif
}
extern "C" bool firmware_bsp_tsc_prepare(struct firmware_vm *vm){
#ifdef SYLE_WINDOWS_GUEST
 return win_tsc_update(&win_bsp_tsc,vm->tsc.adjustment,vm->bsp.mode.ia32e);
#else
 (void)vm;return true;
#endif
}
extern "C" bool firmware_bsp_idle_pic(struct firmware_vm *vm){
#ifdef SYLE_RUNTIME_SMP
 return lpr_after(&vm->bsp.legacy_pic.runtime,&vm->devices->state->legacy.master,PMG_NO_ENTRY,0,0,0,irq_write);
#else
 (void)vm;return false;
#endif
}
extern "C" bool firmware_bsp_console_poll(void){
#if defined(SYLE_FIRMWARE_CONSOLE) && !defined(SYLE_FIRMWARE_DISK)
 return console_poll();
#else
 return true;
#endif
}
extern "C" void firmware_bsp_branch(const char *name){(void)name;BSP_BRANCH(name);}

#ifdef SYLE_GUEST_SMP
#ifdef SYLE_WINDOWS_GUEST
static void fmg_burst_readback(void){
 if(firmware_vm.interrupts.active)win_tpr_readback(bsp_clock_readback);
}
#endif
extern "C" bool syle_round_clock_enter(struct firmware_vm *context){
 struct syle_burst_entry_ops ops{};
 ops.admit=firmware_vcpu_entry_events_valid;
 ops.enter=fmg_burst_enter_cpu;
 ops.safe=safe;
 ops.fatal=fatal;
#ifdef SYLE_WINDOWS_GUEST
 ops.sync_paging=win_sync_paging;
 ops.readback=fmg_burst_readback;
#endif
 return syle_clock_burst_enter(context,host_pool.bsp.host.vmcs.page,&ops);
}
#else
extern "C" bool syle_round_clock_enter(struct firmware_vm *context){(void)context;return false;}
#endif
extern "C" bool syle_round_run_runtime_group(struct firmware_vm *vm){
 (void)vm;
#ifdef SYLE_RUNTIME_PARALLEL
 return fmp_runtime_group(NULL);
#else
 return false;
#endif
}
extern "C" bool syle_round_run_fixed_group(struct firmware_vm *vm,uint64_t low,uint64_t high){
#if defined(SYLE_HOST_PARALLEL) && defined(SYLE_GUEST_SMP) && defined(SYLE_WINDOWS_GUEST) && !defined(SYLE_RUNTIME_PARALLEL)
#ifdef SYLE_TRACE_WINDOWS_IPI
 win_post_receipt_group=true;
#endif
 if(!vm_clock_sync(vm)||!firmware_ap_group(((fmp_cpu_mask)high<<64)|low,NULL))return false;
#ifdef SYLE_TRACE_WINDOWS_IPI
 win_post_receipt_group=false;
#endif
 return true;
#else
 (void)vm;(void)low;(void)high;
 return false;
#endif
}

static bool round_dp_clock_cb(void *c){return vm_clock_sync(static_cast<struct firmware_vm *>(c));}
static void round_dp_exit_cb(void *c,uint64_t reason,uint64_t rip,uint64_t q){
 auto *vm=static_cast<struct firmware_vm *>(c);
 syle_report_round_primary_exit(reason,rip,q,vm->bsp.mode.cr0,vm->bsp.mode.cr4,
  vm->bsp.mode.efer,vm->bsp.native.gpr[0],vm->bsp.native.gpr[2],rd);
}
static bool round_dp_bsp_cb(void *c,uint64_t reason){return syle_bsp_dispatch_receipt(static_cast<struct firmware_vm *>(c),reason);}
static void round_dp_reject_cb(void *c,uint64_t reason,uint64_t rip,uint64_t q){
 auto *vm=static_cast<struct firmware_vm *>(c);
 syle_report_round_dispatch_reject(reason,rip,q,vm->bsp.native.gpr,io_instruction_diag);
}
extern "C" bool syle_round_dispatch_primary(struct firmware_vm *context,uint64_t reason){
 struct syle_bsp_round_dispatch_ops ops{};
 ops.ctx=context;
 ops.out_reason=&fmg_reason;
 ops.trace_quiet=firmware_vm.trace_quiet;
 ops.clock_sync=round_dp_clock_cb;
 ops.rd=rd;
 ops.report_exit=round_dp_exit_cb;
 ops.dispatch_bsp=round_dp_bsp_cb;
 ops.report_reject=round_dp_reject_cb;
 return syle_bsp_round_dispatch_primary(reason,&ops);
}

extern "C" void syle_round_after_exit_diagnostics(struct firmware_vm *vm){
 (void)vm;
#ifdef SYLE_WINDOWS_GUEST
#ifdef SYLE_FIRMWARE_PERSISTENT
  if(pci_pt_active()&&firmware_vm.interrupts.active){
   static struct syle_pci_pt_dump_state pci_pt_dump;
#ifndef SYLE_BOOT_PERF
   const bool ckpt=true;
#else
   const bool ckpt=false;
#endif
   syle_pci_pt_periodic_dump(&pci_pt_dump,firmware_vm.bsp.firmware_apic.reference,ckpt,
                             pci_pt_log_status,host_log_checkpoint);
  }
#endif
#endif
}
#if defined(SYLE_WINDOWS_GUEST) && !defined(SYLE_HOST_PARALLEL)
#ifdef SYLE_FIRMWARE_PERSISTENT
static bool poweroff_flush_cb(void *c){
 (void)c;return firmware_vm.devices->backing.store.flush(firmware_vm.devices->backing.store.ctx);
}
static void poweroff_checkpoint_cb(void){(void)host_log_checkpoint();}
#endif
static void poweroff_reboot_cb(void){syle_machine_reboot_host_cf9(false);}
#endif
extern "C" bool syle_round_platform_poweroff(struct firmware_vm *vm){
 (void)vm;
#if defined(SYLE_WINDOWS_GUEST) && !defined(SYLE_HOST_PARALLEL)
 extern void log_output_mode(unsigned);
 struct syle_machine_poweroff_ops ops{};

 ops.output_mode=log_output_mode;
 ops.log=log_text;
#ifdef SYLE_FIRMWARE_PERSISTENT
 ops.persistent_storage=true;
 ops.log_pci_pt_status=pci_pt_log_status;
 ops.flush_backing=poweroff_flush_cb;
 ops.quiesce_restart=pci_pt_quiesce_restart;
 ops.log_checkpoint=poweroff_checkpoint_cb;
 ops.pci_pt_shutdown=pci_pt_shutdown;
#endif
 ops.is_kvm_env=fwb_kvm_environment;
 ops.reboot_cf9=poweroff_reboot_cb;

 return syle_machine_platform_poweroff(&ops);
#else
 return false;
#endif
}

/* End-of-translation-unit lifecycle adapter for the frozen firmware engine. */
#undef log_text
#undef log_hex

#endif /* SYLE_HV_RUNTIME_BSP_PLATFORM_HPP */
