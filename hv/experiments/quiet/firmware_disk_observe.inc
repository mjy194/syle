#include "../../../hvpp/vm/devices/pio_adapters.h"
#include "../../arch/x86/vmx/io_instruction.h"
#include "../../../hvpp/vm/devices/linux_port80.h"
#include "../../../hvpp/vm/vcpu/ext/debug.h"
#include "../../../hvpp/vm/vcpu/msr.h"
#include "../../../hvpp/vm/devices/pit/channel2.h"
#include "../../firmware_boot_invlpg.h"
#include "../../linux_microcode_model.h"
#include "../../../hvpp/vm/vcpu/msr.h"
#include "../../firmware_boot_cpu.h"
#include "../../../hvpp/vm/vcpu/msr.h"
#include "../../firmware_irq_lvt.h"
#include "../../firmware_disk.h"
#include "../../../hvpp/vm/devices/virtio_blk/ram_adapter.h"
/* Explicit profile adapter: no token replacement of transport APIs. */
static bool disk_transport_init(firmware_disk_device *s,struct vro_io io,const uint8_t *bytes,size_t size){
#ifdef SYLE_FIRMWARE_PERSISTENT
 return persistent_init(s,io,bytes,size);
#else
 return vrt_init(s,io,bytes,size);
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
static uint64_t disk_notifies,disk_completions;
bool firmware_disk_bind(const void*p,size_t n){
 if(disk_bytes||!p||n!=64u*1024u*1024u)return false;
 disk_bytes=p;disk_size=n;return true;
}
static bool disk_port(uint16_t p){return firmware_vm.devices->disk->bar&&!firmware_vm.devices->disk->probe&&(firmware_vm.devices->disk->command&1)&&p>=firmware_vm.devices->disk->bar&&(uint32_t)p-firmware_vm.devices->disk->bar<64;}
static bool disk_dispatch(uint64_t rip,uint64_t q,unsigned len,bool config){
 uint8_t b[15];unsigned available=(unsigned)io_instruction_fetch(rip,b);
 unsigned size=q&7,width=size==3?4:size==1?2:1,port=(q>>16)&65535;
 bool input=(q&8)!=0;
 if(firmware_vm.devices->disk->failed||!irq_identity()||!observation_ok()||!vmx_scalar_io_encoding(q,len,b,available)||
    (!(q&64)&&(uint16_t)firmware_vm.bsp.native.gpr[3]!=port))return false;
 struct vrt next=*firmware_vm.devices->disk;uint32_t value=(uint32_t)firmware_vm.bsp.native.gpr[0];bool ok;
 if(width<4)value&=(1u<<(width*8))-1;
 if(config){
  unsigned off=(firmware_vm.devices->state->pci.pci.address&252)+(port-0xcfc);
  if(!input&&off==16&&width==4&&value!=UINT32_MAX){
   uint32_t base=value&0xffffffc0u;
   if(base&&(base<0xc000||base>0xdfc0||(base<console_state.bar+8&&console_state.bar<base+64)))return false;
  }
  ok=disk_transport_config(&next,off,width,!input,&value);
 }else{
  unsigned off=port-next.bar;
  if(!input&&off==8&&value){
   uint8_t a[2],u[2];uint64_t base=(uint64_t)value<<12;
   if(!next.io.read(next.io.ctx,base+2050,a,2)||!next.io.read(next.io.ctx,base+4098,u,2)||a[0]||a[1]||u[0]||u[1])return false;
  }
  ok=disk_transport_io(&next,(uint16_t)port,width,!input,&value);
 }
 if(!ok||!pic_write(0,0x681e,rip+len)){firmware_vm.devices->disk->failed=true;firmware_vm.devices->disk->backend.failed=true;vfr_abort(&firmware_vm.devices->disk_ram);return false;}
 if(!config&&!input&&port-next.bar==16){disk_notifies++;disk_completions=firmware_vm.devices->disk_ram.publications;}
 *firmware_vm.devices->disk=next;
#ifdef SYLE_FIRMWARE_PERSISTENT
 if(!persistent_irq(vrwt_irq(firmware_vm.devices->disk))){firmware_vm.devices->disk->failed=true;return false;}
#endif
 if(input){uint64_t mask=width==4?UINT32_MAX:(UINT64_C(1)<<(width*8))-1;firmware_vm.bsp.native.gpr[0]=width==4?value:(firmware_vm.bsp.native.gpr[0]&~mask)|value;}
 return true;
}

static bool disk_clock_ready(void){return clock_source.sample&&clock_source.properties.verified&&clock_source.properties.invariant&&clock_source.properties.hz==10000000&&firmware_vm.bsp.firmware_apic.epoch==clock_source.properties.epoch;}
static struct lmc_state disk_microcode;
static bool disk_read_field(void*x,uint32_t field,uint64_t*out){(void)x;return rd(field,out);}
static bool disk_linux_msr_supported(uint32_t id){
 return id==0x3a||id==0x140||(id>=0x174&&id<=0x176)||id==0x8b||id==0xc0000100u||id==0xc0000101u||id==0xc0000102u||(id>=0xc0000081u&&id<=0xc0000084u);
}
static bool disk_gs_msr(uint64_t rip,unsigned reason,unsigned len){
 uint8_t bytes[15];size_t n=io_instruction_fetch(rip,bytes);uint64_t gs;
 if(len!=2||n<2||bytes[0]!=0x0f||bytes[1]!=(reason==31?0x32:0x30)||!rd(0x6810,&gs))return false;
 uint32_t id=(uint32_t)firmware_vm.bsp.native.gpr[2];
 if(id==0xc0000101)return lgsc_apply(firmware_vm.bsp.native.gpr,rip,gs,0,reason,len,0,pic_write);
 if(id==0x8b)return lmc_msr(&disk_microcode,firmware_vm.bsp.native.gpr,rip,0,reason,len,0,pic_write);
 struct fcp_result basic,ext;uint64_t fs;
 if(!fboot_query(&cpu,disk_clock_ready(),1,0,&basic)||!fboot_query(&cpu,disk_clock_ready(),0x80000001,0,&ext)||!rd(0x680e,&fs))return false;
 if(id>=0x174&&id<=0x176)return lse_apply(firmware_vm.bsp.native.gpr,rip,0,reason,len,basic.d,ext.d,0,disk_read_field,0,pic_write);
 if(id==0x3a||id==0x140){
  /* VMX/SMX/MONITOR/CPUID-faulting are not exposed in this fixed CPU. */
  if(basic.c||basic.a!=0x600||(id==0x3a&&reason!=31)||(reason==32&&((uint32_t)firmware_vm.bsp.native.gpr[0]||(uint32_t)firmware_vm.bsp.native.gpr[3])))return false;
  if(!pic_write(0,0x681e,rip+len))return false;
  if(reason==31){firmware_vm.bsp.native.gpr[0]=id==0x3a?1:0;firmware_vm.bsp.native.gpr[3]=0;}
  return true;
 }
 return lmbr_apply(firmware_vm.bsp.native.gpr,rip,0,reason,len,basic.d,ext.d,fs,&firmware_vm.bsp.state,0,pic_write);
}
static bool disk_cr_encoding(uint64_t rip,uint64_t q,unsigned len){
 uint8_t bytes[15];size_t n=io_instruction_fetch(rip,bytes);return fboot_cr_encoding(q,len,bytes,n);
}
static bool disk_invlpg(uint64_t rip,uint64_t linear,unsigned len){
 if(rip>UINT64_MAX-len||(((rip+len)>>47)!=0&&((rip+len)>>47)!=0x1ffff))return false;
 uint8_t bytes[15];size_t n=io_instruction_fetch(rip,bytes);uint64_t regs[16],primary,secondary,rsp,eptp;
 static const unsigned rm[16]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 if(!irq_identity()||!rd(0x681c,&rsp)||!rd(0x4002,&primary)||!(primary&0x200)||
    !rd(0x401e,&secondary)||secondary!=0xc2||!rd(0x201a,&eptp)||eptp!=firmware_vm.memory->eptp)return false;
 for(unsigned i=0;i<16;i++)regs[i]=i==4?rsp:firmware_vm.bsp.native.gpr[rm[i]];
 if(!fbinv_decode(bytes,n,len,regs,linear)||!host_pool.bsp.ops.invept(host_pool.bsp.ops.context,firmware_vm.memory->eptp))return false;
 /* VPID disabled: next entry invalidates guest linear/combined caches. Never
  * issue native INVLPG against the operand in the host address space. */
 return pic_write(0,0x681e,rip+len);
}

static struct lpit2 disk_pit2;static bool disk_pit2_ready;
static bool disk_pit2_io(uint64_t rip,uint64_t q,unsigned len){
 uint8_t bytes[15];unsigned n=(unsigned)io_instruction_fetch(rip,bytes);
 if(!vmx_scalar_io_encoding(q,len,bytes,n)||!clock_sync()||!irq_identity()||firmware_vm.bsp.firmware_apic.reference<firmware_vm.bsp.firmware_apic.clock.timer.origin)return false;
 uint64_t delta=firmware_vm.bsp.firmware_apic.reference-firmware_vm.bsp.firmware_apic.clock.timer.origin;
 if(delta/10000000>UINT64_MAX/LPIT_HZ)return false;
 uint64_t tick=(delta/10000000)*LPIT_HZ+(delta%10000000)*LPIT_HZ/10000000;
 if(!disk_pit2_ready){if(!lpit2_init(&disk_pit2,tick))return false;disk_pit2_ready=true;}
 return lpit2_io(&disk_pit2,firmware_vm.bsp.native.gpr,rip,0,30,q,len,tick,0,pic_write)==LPIT_COMMITTED;
}

static bool disk_debug(uint64_t rip,uint64_t q,unsigned len,uint64_t flags,uint64_t block,uint64_t pending,uint32_t vector){
 (void)debug_read_dispatch;
 struct fcmd_gate gate;uint64_t event,r[16];uint8_t b[15];size_t n=io_instruction_fetch(rip,b);
 if(!clock_sync()||!irq_identity()||!observation_ok()||!de_gate(&gate)||!firmware_vm.bsp.debug_read.ready||firmware_vm.bsp.debug_read.failed||
 block||pending||vector||!rd(0x4016,&event)||event)return false;
 static const unsigned map[16]={0,2,3,1,0,6,4,5,7,8,9,10,11,12,13,14};
 for(unsigned i=0;i<16;i++){if(i==4){if(!rd(0x681c,&r[i]))return false;}else r[i]=firmware_vm.bsp.native.gpr[map[i]];}
 if(!fbd_apply(&firmware_vm.bsp.debug,r,rip,flags,q,len,b,n,0,irq_write)){if(firmware_vm.bsp.debug.failed)firmware_vm.bsp.debug_read.failed=true;return false;}
 for(unsigned i=0;i<16;i++)if(i!=4)firmware_vm.bsp.native.gpr[map[i]]=r[i];
 return true;
}

#include "../../../hvpp/vm/devices/legacy_isa.h"
#include "../../linux_pic04_runtime.h"
static struct lpd_domain disk_legacy;
static struct lpr_runtime disk_pic_run;
static bool disk_legacy_ready;
static uint64_t disk_pic_receipts,disk_irq0_receipts,disk_irq4_receipts,disk_rx_sent,disk_rx_read;
#ifdef SYLE_FIRMWARE_PERSISTENT
static uint64_t disk_irq5_receipts;
#endif
static bool disk_tick(void){
 if(!disk_legacy_ready)return true;
 if(firmware_vm.bsp.firmware_apic.reference<firmware_vm.bsp.firmware_apic.clock.timer.origin)return false;
 uint64_t d=firmware_vm.bsp.firmware_apic.reference-firmware_vm.bsp.firmware_apic.clock.timer.origin;
 if(d/10000000>UINT64_MAX/LPIT_HZ)return false;
 uint64_t t=d/10000000*LPIT_HZ+d%10000000*LPIT_HZ/10000000;
 return lpd_tick(&disk_legacy,t);
}
static bool disk_legacy_init(void){
#ifdef SYLE_FIRMWARE_PERSISTENT
 const uint8_t pic_sources=49;
#else
 const uint8_t pic_sources=17;
#endif
 if(disk_legacy_ready||!lpd_init_sources(&disk_legacy,(uint64_t)(uintptr_t)&disk_legacy,pic_sources))return false;
 disk_legacy_ready=true;return disk_tick();
}
static bool disk_pic_route(void){
 if(disk_pic_active)return true;
 if(!disk_legacy_ready||!irq_identity()||!flq_pic_quiet(&firmware_vm.devices->state->pic)||!firmware_vm.bsp.irq_session.ready||
 firmware_vm.bsp.irq_session.failed||firmware_vm.bsp.irq_session.busy||firmware_vm.bsp.irq_session.active_attempt||firmware_vm.bsp.irq_session.event.phase!=LEI_IDLE||
 !firmware_vm.bsp.irq_session.owner.masked||firmware_vm.bsp.irq_session.owner.pending||firmware_vm.bsp.irq_session.owner.in_service||firmware_vm.bsp.irq_session.owner.reserved||
 firmware_vm.bsp.irq_window.armed||firmware_vm.bsp.halt.halted||!lpd_valid(&disk_legacy)||disk_legacy.master.initialized||
 disk_legacy.master.irr||disk_legacy.master.isr||disk_legacy.master.reserved.serial)return false;
 /* ICW1 reinitializes the cold source-free master. Preserve the slave's live
  * masks/configuration; PIT and UART state remain in this same device domain. */
 disk_legacy.slave=firmware_vm.devices->state->pic;disk_legacy.slave.master=255;
 if(!lpr_init(&disk_pic_run,&disk_legacy.master,host_pool.bsp.host.caps.primary)||!fag_lint0_route_enable(&firmware_vm.bsp.firmware_apic.device)||
 !irq_write(0,0x4004,0x42))return false;
 /* Normal guest exceptions, including Linux's INT3 alternatives self-test,
  * are delivered by VMX. #DB remains intercepted: no active debug support.
  * #UD stays a terminal unsupported-instruction diagnostic in this profile. */
 disk_pic_active=true;
 log_text("OVMF.DISK PIC_ExtINT_route enabled old_APIC_timer_masked_no_pending1\n");return true;
}
static bool disk_pic_entry_ok(uint64_t flags){
 return disk_pic_active&&disk_legacy_ready&&!disk_pic_run.failed&&
 firmware_vm.bsp.firmware_apic.device.lint0_extint_routed&&!firmware_vm.bsp.firmware_apic.device.lint0_extint_deasserted&&
 firmware_vm.bsp.firmware_apic.device.apic.lvt[3]==0x700&&(firmware_vm.bsp.firmware_apic.device.apic.irq.svr&0x100)&&
 firmware_vm.bsp.irq_session.owner.masked&&!firmware_vm.bsp.irq_session.owner.pending&&!firmware_vm.bsp.irq_session.owner.in_service&&!firmware_vm.bsp.irq_session.owner.reserved&&
 !firmware_vm.bsp.irq_window.armed&&lpd_entry_ok(&disk_legacy,flags);
}
static struct lp80_state disk_post;
static bool disk_legacy_io(uint64_t rip,uint64_t q,unsigned len,uint64_t flags){
 uint8_t b[15];size_t n=io_instruction_fetch(rip,b);unsigned p=q>>16;
 if(!vmx_scalar_io_encoding(q,len,b,n)||!irq_identity()||!clock_sync()||!disk_tick())return false;
 if(p==0x80)return lp80_io(&disk_post,firmware_vm.bsp.native.gpr,rip,0,30,q,len,0,irq_write);
 /* Explicit unpopulated ISA serial slots: open-bus reads and ignored writes. */
 if((p>=0x2f8&&p<=0x2ff)||(p>=0x3e8&&p<=0x3ef)||(p>=0x2e8&&p<=0x2ef)){
  if((q&7)||!irq_write(0,0x681e,rip+len))return false;
  if(q&8)firmware_vm.bsp.native.gpr[0]=(firmware_vm.bsp.native.gpr[0]&~UINT64_C(255))|255;
  return true;
 }
 if(p>=0x3f8&&p<=0x3ff){
  bool read_rx=(q&8)&&p==0x3f8&&!(disk_legacy.uart.uart.lcr&128)&&disk_legacy.uart.uart.rc;
  if(!lpd_uart_io(&disk_legacy,firmware_vm.bsp.native.gpr,rip,q,len,0,irq_write))return false;
  if(read_rx)disk_rx_read++;
  bool available;uint8_t byte;
  if(!lpd_recv(&disk_legacy,&available,&byte))return false;
  if(available){if(console_count>=sizeof console_output)return false;console_output[console_count++]=byte;console_live_byte(byte);}
  return true;
 }
 if(p==0x40||p==0x43)return lpd_pit_io(&disk_legacy,firmware_vm.bsp.native.gpr,rip,q,len,disk_legacy.timer.tick,0,irq_write);
 if(!disk_pic_active&&(!(q&8)&&p==0x20&&(uint8_t)firmware_vm.bsp.native.gpr[0]==0x11)&&!disk_pic_route())return false;
 if(!disk_pic_active)return false;
 return lpd_ports(&disk_legacy,firmware_vm.bsp.native.gpr,rip,q,len,flags,0,irq_write);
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

#include "../../../hvpp/vm/vcpu/firmware_gp_policy.h"
static struct vcpu_gp_event disk_gp;
static struct fbg_history disk_gp_history;
static bool disk_gp_pending(void){return disk_gp.pending;}
static bool disk_inject_gp(uint64_t rip,unsigned len){
 struct fbg_exit e={.rip=rip};struct fmm_memory m={.memory=firmware_vm.memory};uint64_t ar,cs,v;
 const uint32_t zero[]={0x4016,0x4018,0x401a,0x4824,0x4826,0x6822};
 if(len!=2||(uint32_t)firmware_vm.bsp.native.gpr[2]!=0xce||!irq_identity()||!disk_pic_active||
 disk_pic_run.inflight||disk_pic_run.irq.event.phase!=LEI_IDLE||disk_legacy.master.reserved.serial||
 firmware_vm.bsp.irq_window.armed||disk_pic_window||firmware_vm.bsp.halt.halted)return false;
 for(unsigned i=0;i<sizeof zero/sizeof*zero;i++)if(!rd(zero[i],&v)||v)return false;
 if(!rd(0x6800,&m.cr0)||!rd(0x6802,&m.cr3)||!rd(0x6804,&m.cr4)||!rd(0x2806,&m.efer)||
 !rd(0x6808,&m.cs_base)||!rd(0x4816,&ar)||ar>UINT32_MAX||!rd(0x0802,&cs)||cs>UINT16_MAX||
 !rd(0x681c,&e.rsp)||!rd(0x6818,&e.idtr)||!rd(0x4812,&e.idt_limit)||!rd(0x6816,&e.gdtr)||!rd(0x4810,&e.gdt_limit)||!rd(0x6820,&e.flags))return false;
 m.cs_ar=(uint32_t)ar;m.cs_selector=(uint16_t)cs;
 bool ok=fbg_inject(&disk_gp,&disk_gp_history,&m,&e,0,irq_write);
 log_text("OVMF.DISK unsupported_MSR_CE_GP injected=");log_hex(ok);log_text(" count=");log_hex(disk_gp_history.count);log_text("\n");return ok;
}
static bool disk_gp_entry(void){
 uint64_t v;
 if(disk_gp.failed)return false;
 if(!disk_gp.pending)return true;
 if(!irq_identity()||disk_pic_run.inflight||disk_pic_run.irq.event.phase!=LEI_IDLE||disk_legacy.master.reserved.serial||disk_pic_window||firmware_vm.bsp.irq_window.armed||
 !rd(0x4016,&v)||v!=0x80000b0d||!rd(0x4018,&v)||v||!rd(0x401a,&v)||v||!rd(0x4826,&v)||v||!rd(0x4824,&v)||v)return false;
 return true;
}
static bool disk_gp_after(bool proven,uint32_t reason,uint32_t vector,uint32_t interruption){
 return proven&&irq_identity()&&fbg_after(&disk_gp,reason,vector,interruption,0,irq_write);
}

static bool disk_cs_identity(uint64_t cs,uint64_t ar){
 if(!(cs&7))return (ar&~UINT64_C(1))==0xa09a;
 uint64_t base,limit,ss,ssar;
 return disk_pic_active&&(cs&7)==3&&(ar&~UINT64_C(1))==0xa0fa&&
 rd(0x6808,&base)&&!base&&rd(0x4802,&limit)&&limit==UINT32_MAX&&
 rd(0x0804,&ss)&&ss&&ss<=UINT16_MAX&&(ss&7)==3&&rd(0x4818,&ssar)&&ssar==0xc0f3&&
 rd(0x680a,&base)&&!base&&rd(0x4804,&limit)&&limit==UINT32_MAX;
}
