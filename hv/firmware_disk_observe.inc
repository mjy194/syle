#include "../hvpp/vm/devices/pio_adapters.h"
#include "arch/x86/vmx/io_instruction.h"
#include "arch/x86/vmx/retire.h"
#include "../hvpp/vm/devices/linux_port80.h"
#include "../hvpp/vm/vcpu/ext/debug.h"
#include "../hvpp/vm/vcpu/msr.h"
#include "../hvpp/vm/devices/pit/channel2.h"
#include "firmware_boot_invlpg.h"
#include "linux_microcode_model.h"
#include "../hvpp/vm/vcpu/msr.h"
#include "firmware_boot_cpu.h"
#include "../hvpp/vm/vcpu/msr.h"
#include "firmware_irq_lvt.h"
#include "firmware_disk.h"
#include "../hvpp/boot/firmware_ram_adapter.h"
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
static bool disk_port(const struct firmware_vm *vm,uint16_t p){return vm->devices.disk->bar&&!vm->devices.disk->probe&&(vm->devices.disk->command&1)&&p>=vm->devices.disk->bar&&(uint32_t)p-vm->devices.disk->bar<64;}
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
  if(!input&&off==16&&width==4&&value!=UINT32_MAX){
   uint32_t base=value&0xffffffc0u;
   if(base&&(base<0xc000||base>0xdfc0||(base<vm->devices.state->console.bar+8&&vm->devices.state->console.bar<base+64)))return false;
  }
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
 return id==0x1a0||id==0x3a||id==0x140||(id>=0x174&&id<=0x176)||id==0x8b||id==0xc0000100u||id==0xc0000101u||id==0xc0000102u||(id>=0xc0000081u&&id<=0xc0000084u);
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
 if(vm->bsp.firmware_apic.reference<vm->bsp.firmware_apic.clock.timer.origin)return false;
 uint64_t delta=vm->bsp.firmware_apic.reference-vm->bsp.firmware_apic.clock.timer.origin;
 if(delta/10000000>UINT64_MAX/LPIT_HZ)return false;
 uint64_t tick=(delta/10000000)*LPIT_HZ+(delta%10000000)*LPIT_HZ/10000000;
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

#include "../hvpp/vm/devices/legacy_isa.h"
#include "linux_pic04_runtime.h"
#ifdef SYLE_WINDOWS_GUEST
static bool firmware_hpet_tick(struct firmware_vm *vm,uint64_t now);
#endif
static bool disk_tick(struct firmware_vm *vm){
 if(!vm->devices.state->legacy_ready)return true;
 if(vm->bsp.firmware_apic.reference<vm->bsp.firmware_apic.clock.timer.origin)return false;
 uint64_t d=vm->bsp.firmware_apic.reference-vm->bsp.firmware_apic.clock.timer.origin;
 if(d/10000000>UINT64_MAX/LPIT_HZ)return false;
 uint64_t t=d/10000000*LPIT_HZ+d%10000000*LPIT_HZ/10000000;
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
 uint32_t exceptions=(uint32_t)(bitmap&~UINT64_C(0xa))|0x40u|(intercept_db?2u:0);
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
 if((p>=0x2f8&&p<=0x2ff)||(p>=0x3e8&&p<=0x3ef)||(p>=0x2e8&&p<=0x2ef)){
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
 if(staged&&source!=0&&source!=4){
#ifdef SYLE_FIRMWARE_PERSISTENT
  if(source==5)vm->bsp.legacy_pic.irq5_receipts++;
  else
#endif
  return false;
 }
 return true;
}
static bool disk_input(void){
 if(!firmware_vm.bsp.legacy_pic.active)return console_poll();
 if(firmware_vm.devices.state->legacy.uart.uart.rc)return true;
 uint8_t status;__asm__ volatile("inb %1,%0":"=a"(status):"Nd"((uint16_t)0x3fd));
 if(status==255||(status&0x1e))return false;
 if(status&1){uint8_t b;bool accepted;__asm__ volatile("inb %1,%0":"=a"(b):"Nd"((uint16_t)0x3f8));if(!lpd_send(&firmware_vm.devices.state->legacy,b,&accepted)||!accepted)return false;}
 return true;
}

#ifdef SYLE_WINDOWS_GUEST
#include "arch/x86/code_segment.h"
#endif
static bool disk_cs_identity(uint64_t cs,uint64_t ar){
 /* CS.limit and its granularity are ignored for 64-bit code. */
 if(!(cs&7))return (ar&~UINT64_C(0x8001))==0x209a;
 uint64_t base,limit,ss,ssar;
#ifdef SYLE_WINDOWS_GUEST
 /* Long-mode user CS and SS ignore segment limits and granularity. */
 if(win_irq_active()&&x86_flat_user32_cs(cs,ar))
  return rd(0x6808,&base)&&!base&&rd(0x4802,&limit)&&limit==UINT32_MAX&&
   rd(0x0804,&ss)&&ss<=UINT16_MAX&&(ss&7)==3&&rd(0x4818,&ssar)&&(ssar&~UINT64_C(1))==0xc0f2&&
   rd(0x680a,&base)&&!base&&rd(0x4804,&limit)&&limit==UINT32_MAX;
 if(win_irq_active())
  return (cs&7)==3&&(ar&~UINT64_C(0x8001))==0x20fa&&
   rd(0x6808,&base)&&!base&&rd(0x0804,&ss)&&ss&&ss<=UINT16_MAX&&(ss&7)==3&&
   rd(0x4818,&ssar)&&(ssar&~UINT64_C(0xc001))==0xf2&&rd(0x680a,&base)&&!base;
#endif
 return firmware_vm.bsp.legacy_pic.active&&(cs&7)==3&&(ar&~UINT64_C(1))==0xa0fa&&
 rd(0x6808,&base)&&!base&&rd(0x4802,&limit)&&limit==UINT32_MAX&&
 rd(0x0804,&ss)&&ss&&ss<=UINT16_MAX&&(ss&7)==3&&rd(0x4818,&ssar)&&ssar==0xc0f3&&
 rd(0x680a,&base)&&!base&&rd(0x4804,&limit)&&limit==UINT32_MAX;
}
