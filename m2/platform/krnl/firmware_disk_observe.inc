#include "linux_port80.h"
#include "firmware_boot_debug.h"
#include "linux_sysenter_msr.h"
#include "linux_pit2.h"
#include "firmware_boot_invlpg.h"
#include "linux_microcode_model.h"
#include "linux_msr_bank.h"
#include "firmware_boot_cpu.h"
#include "linux_gs_commit.h"
#include "firmware_irq_lvt_mask.h"
#include "firmware_disk.h"
#include "virtio_blk/firmware_ram_adapter.h"
static const uint8_t*disk_bytes;static size_t disk_size;
static struct vrt disk_state;static struct vfr disk_ram;
static uint64_t disk_notifies,disk_completions;
bool firmware_disk_bind(const void*p,size_t n){
 if(disk_bytes||!p||n!=64u*1024u*1024u)return false;
 disk_bytes=p;disk_size=n;return true;
}
static bool disk_port(uint16_t p){return disk_state.bar&&!disk_state.probe&&(disk_state.command&1)&&p>=disk_state.bar&&(uint32_t)p-disk_state.bar<64;}
static bool disk_cpu_io(uint64_t g[15],uint64_t rip,uint64_t q,unsigned len,bool config){
 uint8_t b[15];unsigned available=(unsigned)io_instruction_fetch(rip,b);
 unsigned size=q&7,width=size==3?4:size==1?2:1,port=(q>>16)&65535;
 bool input=(q&8)!=0;
 if(disk_state.failed||!observation_ok()||!fpp_encoding(q,len,b,available)||
    (!(q&64)&&(uint16_t)g[3]!=port))return false;
 uint32_t value=(uint32_t)g[0];
 if(width<4)value&=(1u<<(width*8))-1;
#ifdef SYLE_BOOT_PERF
 if(disk_state.deferred&&!input){
  bool queue_reset=!config&&!value&&(port==disk_state.bar+8u||port==disk_state.bar+18u);
  bool stop_dma=config&&((pci.pci.address&252)+(port-0xcfc)==4)&&!(value&4);
  if((queue_reset||stop_dma)&&!persistent_drain())return false;
 }
#endif
 struct vrt next=disk_state;bool ok;
 if(config){
  unsigned off=(pci.pci.address&252)+(port-0xcfc);
  if(!input&&off==16&&width==4&&value!=UINT32_MAX){
   uint32_t base=value&0xffffffc0u;
   if(base&&(base<0xc000||base>0xdfc0||(base<console_state.bar+8&&console_state.bar<base+64)))return false;
  }
  ok=vrt_config(&next,off,width,!input,&value);
 }else{
  unsigned off=port-next.bar;
  if(!input&&off==8&&value){
   uint8_t a[2],u[2];uint64_t base=(uint64_t)value<<12;
   if(!next.io.read(next.io.ctx,base+2050,a,2)||!next.io.read(next.io.ctx,base+4098,u,2)||a[0]||a[1]||u[0]||u[1])return false;
  }
#ifdef SYLE_BOOT_PERF
  bool notify=!next.deferred&&!input&&off==16;
  uint64_t start=notify?fmp_tsc():0;
#endif
  ok=vrt_io(&next,(uint16_t)port,width,!input,&value);
#ifdef SYLE_BOOT_PERF
  if(notify){
   uint64_t ticks=fmp_tsc()-start;
   perf_disk_ticks+=ticks;
   if(ticks>perf_disk_max)perf_disk_max=ticks;
  }
#endif
 }
 if(!ok||!pic_write(0,0x681e,rip+len)){disk_state.failed=true;
#ifdef SYLE_FIRMWARE_PERSISTENT
  disk_state.backend.failure_line=next.backend.failure_line;
#endif
  disk_state.backend.failed=true;vfr_abort(&disk_ram);return false;}
 if(!config&&!input&&port-next.bar==16){disk_notifies++;disk_completions=disk_ram.publications;}
 disk_state=next;
#ifdef SYLE_FIRMWARE_PERSISTENT
 if(!persistent_irq(vrwt_irq(&disk_state))){disk_state.failed=true;return false;}
#endif
 if(input){uint64_t mask=width==4?UINT32_MAX:(UINT64_C(1)<<(width*8))-1;g[0]=width==4?value:(g[0]&~mask)|value;}
 return true;
}

static bool disk_dispatch(uint64_t rip,uint64_t q,unsigned len,bool config){
 return irq_identity()&&disk_cpu_io(native.gpr,rip,q,len,config);
}
static bool disk_clock_ready(void){return clock_source.sample&&clock_source.properties.verified&&clock_source.properties.invariant&&clock_source.properties.hz==10000000&&active_apic.epoch==clock_source.properties.epoch;}
static struct lmc_state disk_microcode;
static bool disk_read_field(void*x,uint32_t field,uint64_t*out){(void)x;return rd(field,out);}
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
#ifdef SYLE_M2_NESTED
   if(id==0x3a&&nested_enabled)g[0]|=4; /* Locked, VMX permitted outside SMX. */
#endif
   g[3]=0;
  }
  return true;
 }
 return lmbr_apply(g,rip,0,reason,len,basic.d,ext.d,fs,saved,0,pic_write);
}
static bool disk_gs_msr(uint64_t rip,unsigned reason,unsigned len){
 return disk_cpu_msr(native.gpr,&state,&disk_microcode,rip,reason,len);
}
static bool disk_cr_encoding(uint64_t rip,uint64_t q,unsigned len){
 uint8_t bytes[15];size_t n=io_instruction_fetch(rip,bytes);return fboot_cr_encoding(q,len,bytes,n);
}
static bool disk_cpu_invlpg(const uint64_t g[15],uint64_t rip,uint64_t linear,unsigned len,bool scaled_tsc){
 if(rip>UINT64_MAX-len||(((rip+len)>>47)!=0&&((rip+len)>>47)!=0x1ffff))return false;
 uint64_t primary,secondary,eptp;
#ifndef SYLE_M2_WINDOWS
 uint8_t bytes[15];size_t n=io_instruction_fetch(rip,bytes);uint64_t regs[16],rsp;
 static const unsigned rm[16]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 if(!rd(0x681c,&rsp))return false;
#endif
 if(!rd(0x4002,&primary)||!(primary&0x200)||
    !rd(0x401e,&secondary)||secondary!=(0xc2|(scaled_tsc?1u<<25:0))||
    !rd(0x201a,&eptp)||eptp!=mem.eptp)return false;
#ifdef SYLE_M2_WINDOWS
 /* VMX supplies both the decoded instruction length and linear address.
  * VPID is disabled by the checked secondary controls, so the next entry
  * invalidates the guest translations on this vCPU. */
 uint64_t cs;
 (void)g;(void)linear;
 if(!len||len>15||!rd(0x0802,&cs)||(cs&3))return false;
#else
 for(unsigned i=0;i<16;i++)regs[i]=i==4?rsp:g[rm[i]];
 if(!fbinv_decode(bytes,n,len,regs,linear))return false;
#ifdef SYLE_M2_RUNTIME_PARALLEL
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
#ifdef SYLE_M2_WINDOWS
 scaled=win_bsp_tsc.sequence!=0;
#endif
 return irq_identity()&&disk_cpu_invlpg(native.gpr,rip,linear,len,scaled);
}

static struct lpit2 disk_pit2;static bool disk_pit2_ready;
static bool disk_cpu_pit2_io(uint64_t *g,uint64_t rip,uint64_t q,unsigned len){
 if(active_apic.reference<active_apic.clock.timer.origin)return false;
 uint64_t delta=active_apic.reference-active_apic.clock.timer.origin;
 if(delta/10000000>UINT64_MAX/LPIT_HZ)return false;
 uint64_t tick=(delta/10000000)*LPIT_HZ+(delta%10000000)*LPIT_HZ/10000000;
 if(!disk_pit2_ready){if(!lpit2_init(&disk_pit2,tick))return false;disk_pit2_ready=true;}
 return lpit2_io(&disk_pit2,g,rip,0,30,q,len,tick,0,pic_write)==LPIT_COMMITTED;
}
static bool disk_pit2_io(uint64_t rip,uint64_t q,unsigned len){
 uint8_t bytes[15];unsigned n=(unsigned)io_instruction_fetch(rip,bytes);
 if(!fpp_encoding(q,len,bytes,n)||!clock_sync()||!irq_identity())return false;
 return disk_cpu_pit2_io(native.gpr,rip,q,len);
}

static struct fbd_bank disk_debug_bank;
static bool disk_debug(uint64_t rip,uint64_t q,unsigned len,uint64_t flags,uint64_t block,uint64_t pending,uint32_t vector){
 (void)debug_read_dispatch;
 struct fcmd_gate gate;uint64_t event,r[16];uint8_t b[15];size_t n=io_instruction_fetch(rip,b);
 if(!clock_sync()||!irq_identity()||!observation_ok()||!de_gate(&gate)||!debug_bank.ready||debug_bank.failed||
 block||pending||vector||!rd(0x4016,&event)||event)return false;
 static const unsigned map[16]={0,2,3,1,0,6,4,5,7,8,9,10,11,12,13,14};
 for(unsigned i=0;i<16;i++){if(i==4){if(!rd(0x681c,&r[i]))return false;}else r[i]=native.gpr[map[i]];}
#ifdef SYLE_M2_WINDOWS
 disk_debug_bank.single_step=(native.guest_dr6&(1u<<14))!=0;
#endif
 if(!fbd_apply(&disk_debug_bank,r,rip,flags,q,len,b,n,0,irq_write)){if(disk_debug_bank.failed)debug_bank.failed=true;return false;}
#ifdef SYLE_M2_WINDOWS
 if((q&0x17)==0x16&&disk_debug_bank.single_step)
  win_first_exit(&win_step_read_seen,"WIN.DR6 guest_read_BS_rip=",rip);
 if((q&0x17)==6)native.guest_dr6=UINT64_C(0xffff0ff0)|((uint64_t)disk_debug_bank.single_step<<14);
#endif
 for(unsigned i=0;i<16;i++)if(i!=4)native.gpr[map[i]]=r[i];
 return true;
}

#include "linux_pic04_domain.h"
#include "linux_pic04_runtime.h"
static struct lpd_domain disk_legacy;
static struct lpr_runtime disk_pic_run;
static bool disk_legacy_ready;
static uint64_t disk_pic_receipts,disk_irq0_receipts,disk_irq4_receipts,disk_rx_sent,disk_rx_read;
#ifdef SYLE_FIRMWARE_PERSISTENT
static uint64_t disk_irq5_receipts;
#endif
#ifdef SYLE_M2_WINDOWS
static bool firmware_hpet_tick(uint64_t now);
#endif
static bool disk_tick(void){
 if(!disk_legacy_ready)return true;
 if(active_apic.reference<active_apic.clock.timer.origin)return false;
 uint64_t d=active_apic.reference-active_apic.clock.timer.origin;
 if(d/10000000>UINT64_MAX/LPIT_HZ)return false;
 uint64_t t=d/10000000*LPIT_HZ+d%10000000*LPIT_HZ/10000000;
#ifdef SYLE_M2_WINDOWS
 if(!firmware_hpet_tick(active_apic.reference))return false;
#endif
 return lpd_tick(&disk_legacy,t);
}
static bool disk_legacy_init(void){
 if(disk_legacy_ready||!lpd_init(&disk_legacy,(uint64_t)(uintptr_t)&disk_legacy))return false;
#ifdef SYLE_M2_DUAL_VCPU
 disk_legacy.replay_periodic=true;
#endif
 disk_legacy_ready=true;return disk_tick();
}
static bool disk_pic_route(void){
 if(disk_pic_active)return true;
 if(!disk_legacy_ready||!irq_identity()||!flq_pic_quiet(&pic)||!irq_session.ready||
 irq_session.failed||irq_session.busy||irq_session.active_attempt||irq_session.event.phase!=LEI_IDLE||
 !irq_session.owner.masked||irq_session.owner.pending||irq_session.owner.in_service||irq_session.owner.reserved||
 irq_window.armed||halt_state.halted||!lpd_valid(&disk_legacy)||disk_legacy.master.initialized||
 disk_legacy.master.irr||disk_legacy.master.isr||disk_legacy.master.reserved.serial)return false;
 /* ICW1 reinitializes the cold source-free master. Preserve the slave's live
  * masks/configuration; PIT and UART state remain in this same device domain. */
 disk_legacy.slave=pic;disk_legacy.slave.master=255;
 uint32_t exceptions=0x42;
#ifdef SYLE_M2_WINDOWS
 if(win_irq_active())exceptions=0x40;
#endif
 if(!lpr_init(&disk_pic_run,&disk_legacy.master,host.caps.primary)||!fag_lint0_route_enable(&active_apic.device)||
 !irq_write(0,0x4004,exceptions))return false;
 /* VMX delivers ordinary guest exceptions, including Linux's INT3 self-test.
  * Windows also owns #DB after I/O APIC handoff. #UD stays intercepted. */
 disk_pic_active=true;
 log_text("OVMF.DISK PIC_ExtINT_route enabled old_APIC_timer_masked_no_pending1\n");return true;
}
static bool disk_pic_entry_ok(uint64_t flags){
 return disk_pic_active&&disk_legacy_ready&&!disk_pic_run.failed&&
 active_apic.device.lint0_extint_routed&&!active_apic.device.lint0_extint_deasserted&&
 active_apic.device.apic.lvt[3]==0x700&&(active_apic.device.apic.irq.svr&0x100)&&
 irq_session.owner.masked&&!irq_session.owner.pending&&!irq_session.owner.in_service&&!irq_session.owner.reserved&&
 !irq_window.armed&&lpd_entry_ok(&disk_legacy,flags);
}
static struct lp80_state disk_post;
#ifdef SYLE_M2_WINDOWS
/* Windows serial.sys uses REP OUTSB for buffered COM1 writes. Commit one
 * byte per exit so each device effect has a matching RSI/RCX update and
 * interrupts remain deliverable between repetitions. */
static bool disk_uart_outs_commit(void *context,uint32_t field,uint64_t value){
 (void)value;
 return field==0x681e&&irq_write(0,field,*(const uint64_t*)context);
}
static bool disk_uart_outs(uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 uint8_t bytes[15],value;uint64_t ar,selector,flags,gpa;
 struct fmm_memory m={.memory=&mem};
 if(q!=UINT64_C(0x3f80030)||len!=2||rip>UINT64_MAX-2||(uint16_t)g[3]!=0x3f8||
    io_instruction_fetch(rip,bytes)<2||bytes[0]!=0xf3||bytes[1]!=0x6e||
    !rd(0x6800,&m.cr0)||!rd(0x6802,&m.cr3)||!rd(0x6804,&m.cr4)||!rd(0x2806,&m.efer)||
    !rd(0x6808,&m.cs_base)||!rd(0x4816,&ar)||!rd(0x0802,&selector)||!rd(0x6820,&flags)||
    (selector&3)||(ar&0x6000)!=0x2000)return false;
 m.cs_ar=(uint32_t)ar;m.cs_selector=(uint16_t)selector;
 if(!g[2])return irq_write(0,0x681e,rip+2);
 uint64_t next_si=g[4]+((flags&0x400)?UINT64_MAX:1);
 if(((flags&0x400)?g[4]==0:g[4]==UINT64_MAX)||
    !fmm_translate(&m,g[4],FMM_READ,&gpa)||!fwm_read_ram(&mem,gpa,&value,1))return false;
 uint64_t regs[15],next_rip=g[2]==1?rip+2:rip;
 for(unsigned i=0;i<15;i++)regs[i]=g[i];
 regs[0]=value;
 if(!lpd_uart_io(&disk_legacy,regs,rip,UINT64_C(0x3f80000),1,&next_rip,disk_uart_outs_commit))return false;
 g[4]=next_si;g[2]--;
 bool available;uint8_t byte;
 if(!lpd_recv(&disk_legacy,&available,&byte))return false;
 if(available){if(console_count==sizeof console_output)console_count=0;console_output[console_count++]=byte;console_live_byte(byte);}
 return true;
}
#endif
static bool disk_uart_io(uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
#ifdef SYLE_M2_WINDOWS
  if(q&16)return disk_uart_outs(g,rip,q,len);
#endif
  unsigned p=q>>16;
  bool read_rx=(q&8)&&p==0x3f8&&!(disk_legacy.uart.uart.lcr&128)&&disk_legacy.uart.uart.rc;
  if(!lpd_uart_io(&disk_legacy,g,rip,q,len,0,irq_write))return false;
  if(read_rx)disk_rx_read++;
  bool available;uint8_t byte;
  if(!lpd_recv(&disk_legacy,&available,&byte))return false;
  if(available){if(console_count==sizeof console_output)console_count=0;console_output[console_count++]=byte;console_live_byte(byte);}
  return true;
}
static bool disk_legacy_io(uint64_t rip,uint64_t q,unsigned len,uint64_t flags){
 uint8_t b[15];size_t n=io_instruction_fetch(rip,b);unsigned p=q>>16;
#ifdef SYLE_M2_WINDOWS
 if(p==0x3f8&&(q&16))return irq_identity()&&clock_sync()&&disk_tick()&&disk_uart_outs(native.gpr,rip,q,len);
#endif
 if(!fpp_encoding(q,len,b,n)||!irq_identity()||!clock_sync()||!disk_tick())return false;
 if(p==0x80)return lp80_io(&disk_post,native.gpr,rip,0,30,q,len,0,irq_write);
 /* Explicit unpopulated ISA serial slots: open-bus reads and ignored writes. */
 if((p>=0x2f8&&p<=0x2ff)||(p>=0x3e8&&p<=0x3ef)||(p>=0x2e8&&p<=0x2ef)){
  if((q&7)||!irq_write(0,0x681e,rip+len))return false;
  if(q&8)native.gpr[0]=(native.gpr[0]&~UINT64_C(255))|255;
  return true;
 }
 if(p>=0x3f8&&p<=0x3ff){
  return disk_uart_io(native.gpr,rip,q,len);
 }
 if(p==0x40||p==0x43)return lpd_pit_io(&disk_legacy,native.gpr,rip,q,len,disk_legacy.timer.tick,0,irq_write);
 if(!disk_pic_active&&(!(q&8)&&p==0x20&&(uint8_t)native.gpr[0]==0x11)&&!disk_pic_route())return false;
 if(!disk_pic_active)return false;
 return lpd_ports(&disk_legacy,native.gpr,rip,q,len,flags,0,irq_write);
}
static bool disk_pic_before(bool*staged){
 struct lei_snapshot snap;uint32_t primary;uint64_t value;
 if(!disk_pic_entry_ok(0)||!irq_snapshot(&snap,&primary)||
 !lpr_before(&disk_pic_run,&disk_legacy.master,&snap,0,disk_read_field,irq_write)||!rd(0x4002,&value))return false;
 disk_pic_window=(value&4)!=0;
 *staged=disk_pic_run.irq.event.phase==LEI_STAGED;
 if(!rd(0x4016,&value)||value!=(*staged?(UINT64_C(0x80000000)|disk_pic_run.irq.event.vector):0))return false;
 return true;
}
static bool disk_pic_after(bool proven,uint32_t reason,uint32_t vector,bool*receipt){
 bool staged=disk_pic_run.irq.event.phase==LEI_STAGED;unsigned source=disk_pic_run.irq.ticket.source;
 if(!lpr_after(&disk_pic_run,&disk_legacy.master,proven?PMG_EXIT:PMG_UNKNOWN,reason,vector,0,irq_write))return false;
 *receipt=staged;if(staged){disk_pic_receipts++;if(source==0)disk_irq0_receipts++;else if(source==4)disk_irq4_receipts++;
#ifdef SYLE_FIRMWARE_PERSISTENT
 else if(source==5)disk_irq5_receipts++;
#endif
 else return false;}
 return true;
}
static bool disk_input(void){
 if(!disk_pic_active)return console_poll();
 if(disk_legacy.uart.uart.rc)return true;
 uint8_t status;__asm__ volatile("inb %1,%0":"=a"(status):"Nd"((uint16_t)0x3fd));
 if(status==255||(status&0x1e))return false;
 if(status&1){uint8_t b;bool accepted;__asm__ volatile("inb %1,%0":"=a"(b):"Nd"((uint16_t)0x3f8));if(!lpd_send(&disk_legacy,b,&accepted)||!accepted)return false;disk_rx_sent++;}
 return true;
}

#include "firmware_boot_gp.h"
static struct fbg_state disk_gp;
static bool disk_gp_pending(void){
#ifdef SYLE_DEBUG_L1_PF
 if(debug_pf[0].pending)return true;
#endif
 return disk_gp.pending;
}
#ifdef SYLE_M2_WINDOWS
static uint64_t disk_exception_info(void){
#ifdef SYLE_DEBUG_L1_PF
 if(debug_pf[0].pending)return 0x80000b0e;
#endif
 return 0x80000b0d;
}
#endif
#ifdef SYLE_M2_WINDOWS
/* Faulting RDMSR/WRMSR keeps its RIP. VMX uses the guest IDT on entry. */
static bool windows_msr_gp(uint64_t flags){
 uint64_t event;
 if(disk_gp.failed||disk_gp.pending||disk_pic_run.inflight||irq_window.armed||
    disk_pic_window||!rd(0x4016,&event)||event)return false;
 if(!wr(0x6820,flags|0x10000)||!wr(0x4018,0)||!wr(0x401a,0)||!wr(0x4016,0x80000b0d))return false;
 disk_gp.pending=true;
 return true;
}
#endif
#ifndef SYLE_M2_WINDOWS
static bool disk_inject_gp(uint64_t rip,unsigned len){
 struct fbg_exit e={.rip=rip};struct fmm_memory m={.memory=&mem};uint64_t ar,cs,v;
 const uint32_t zero[]={0x4016,0x4018,0x401a,0x4824,0x4826,0x6822};
 if(len!=2||(uint32_t)native.gpr[2]!=0xce||!irq_identity()||!disk_pic_active||
 disk_pic_run.inflight||disk_pic_run.irq.event.phase!=LEI_IDLE||disk_legacy.master.reserved.serial||
 irq_window.armed||disk_pic_window||halt_state.halted)return false;
 for(unsigned i=0;i<sizeof zero/sizeof*zero;i++)if(!rd(zero[i],&v)||v)return false;
 if(!rd(0x6800,&m.cr0)||!rd(0x6802,&m.cr3)||!rd(0x6804,&m.cr4)||!rd(0x2806,&m.efer)||
 !rd(0x6808,&m.cs_base)||!rd(0x4816,&ar)||ar>UINT32_MAX||!rd(0x0802,&cs)||cs>UINT16_MAX||
 !rd(0x681c,&e.rsp)||!rd(0x6818,&e.idtr)||!rd(0x4812,&e.idt_limit)||!rd(0x6816,&e.gdtr)||!rd(0x4810,&e.gdt_limit)||!rd(0x6820,&e.flags))return false;
 m.cs_ar=(uint32_t)ar;m.cs_selector=(uint16_t)cs;
 bool ok=fbg_inject(&disk_gp,&m,&e,0,irq_write);
 log_text("OVMF.DISK unsupported_MSR_CE_GP injected=");log_hex(ok);log_text(" count=");log_hex(disk_gp.count);log_text("\n");return ok;
}
#endif
static bool disk_gp_entry(void){
 uint64_t v;
 #ifdef SYLE_DEBUG_L1_PF
 if(debug_pf[0].pending)return rd(0x4016,&v)&&v==0x80000b0e&&
  rd(0x4018,&v)&&v==debug_pf[0].error&&rd(0x401a,&v)&&!v;
#endif
 if(disk_gp.failed)return false;
 if(!disk_gp.pending)return true;
 if(!irq_identity()||disk_pic_run.inflight||disk_pic_run.irq.event.phase!=LEI_IDLE||disk_legacy.master.reserved.serial||disk_pic_window||irq_window.armed||
 !rd(0x4016,&v)||v!=0x80000b0d||!rd(0x4018,&v)||v||!rd(0x401a,&v)||v||!rd(0x4826,&v)||v||!rd(0x4824,&v)||v)return false;
 return true;
}
static bool disk_gp_after(bool proven,uint32_t reason,uint32_t vector,uint32_t interruption){
#ifdef SYLE_M2_WINDOWS
 (void)reason;
#ifdef SYLE_DEBUG_L1_PF
 if(debug_pf[0].pending){
  if(!proven||(vector&0x80000000u)||!wr(0x4016,0)||!wr(0x4018,0))return false;
  debug_pf[0].pending=false;
  return true;
 }
#endif
 if(!proven||!disk_gp.pending||((vector|interruption)&0x80000000u)||
    !wr(0x4016,0)||!wr(0x4018,0)||!wr(0x401a,0))return false;
 disk_gp.pending=false;
 return true;
#else
 return proven&&irq_identity()&&fbg_after(&disk_gp,reason,vector,interruption,0,irq_write);
#endif
}

#ifdef SYLE_M2_WINDOWS
#include "firmware_windows_cs.h"
#endif
static bool disk_cs_identity(uint64_t cs,uint64_t ar){
 /* CS.limit and its granularity are ignored for 64-bit code. */
 if(!(cs&7))return (ar&~UINT64_C(0x8001))==0x209a;
 uint64_t base,limit,ss,ssar;
#ifdef SYLE_M2_WINDOWS
 /* Long-mode user CS and SS ignore segment limits and granularity. */
 if(win_irq_active()&&win_compat_cs(cs,ar))
  return rd(0x6808,&base)&&!base&&rd(0x4802,&limit)&&limit==UINT32_MAX&&
   rd(0x0804,&ss)&&ss<=UINT16_MAX&&(ss&7)==3&&rd(0x4818,&ssar)&&(ssar&~UINT64_C(1))==0xc0f2&&
   rd(0x680a,&base)&&!base&&rd(0x4804,&limit)&&limit==UINT32_MAX;
 if(win_irq_active())
  return (cs&7)==3&&(ar&~UINT64_C(0x8001))==0x20fa&&
   rd(0x6808,&base)&&!base&&rd(0x0804,&ss)&&ss&&ss<=UINT16_MAX&&(ss&7)==3&&
   rd(0x4818,&ssar)&&(ssar&~UINT64_C(0xc001))==0xf2&&rd(0x680a,&base)&&!base;
#endif
 return disk_pic_active&&(cs&7)==3&&(ar&~UINT64_C(1))==0xa0fa&&
 rd(0x6808,&base)&&!base&&rd(0x4802,&limit)&&limit==UINT32_MAX&&
 rd(0x0804,&ss)&&ss&&ss<=UINT16_MAX&&(ss&7)==3&&rd(0x4818,&ssar)&&ssar==0xc0f3&&
 rd(0x680a,&base)&&!base&&rd(0x4804,&limit)&&limit==UINT32_MAX;
}
