#include "../../hvpp/vm/uefi_exits.h"
#include "../../hvpp/vm/bus_legacy.h"
#include "../../hvpp/vm/devices/state.h"
#include "../../hvpp/vm/hpet_runtime.h"
#include "../../hvpp/vm/devices/firmware_piix_pm.h"
#include "../firmware_mmio_memory.h"
#include "../firmware_irq_apic.h"

#include <assert.h>
#include <stdio.h>

static unsigned calls, reads, writes, cpu_queries, rejected_read, kind;
static uint64_t address;
static bool allowed=true, claim_port, claim_mmio, handoff;
static uint64_t gpr[15];
static void trace(const char *s){assert(s);}
static void number(uint64_t n){(void)n;}
static struct vm_device_state devices;
bool fcon_port(const struct fcon_state *state,uint16_t port){assert(state==&devices.console);return port==0x300;}
static bool pt(uint64_t addr,bool port){return port?addr==0xe0:claim_mmio;}
static bool write(uint32_t field,uint64_t value){assert(field==0x681e&&value==0x1001);++writes;return allowed;}
static bool exec_port(enum syle_uefi_port route,const struct firmware_exit_frame *frame,unsigned port){
 assert(frame->rip==0x1000&&frame->len==1&&port==frame->q>>16);
 ++calls;kind=(unsigned)route;return allowed;
}
bool syle_uefi_cmos(const struct syle_uefi_pio *o,uint64_t g[15],const struct firmware_exit_frame *f,bool bsp){
 assert(o->devices==&devices&&g==gpr&&bsp);return exec_port(SYLE_UEFI_CMOS,f,f->q>>16);
}
bool syle_uefi_fwcfg(const struct syle_uefi_pio *o,const struct firmware_exit_frame *f){
 assert(o->devices==&devices);return exec_port(SYLE_UEFI_FWCFG,f,f->q>>16);
}
static bool retiring(uint64_t rip,uint64_t q,uint64_t len,bool *handled){
 assert(rip==0x1000);*handled=claim_port;if(*handled){assert(len==1);++calls;kind=100;assert(q);}return allowed;
}
static bool read(uint32_t field,uint64_t *value){
 ++reads;
 if(reads==rejected_read)return false;
 switch(field){
 case 0x2400:*value=address;break;
 case 0x4816:*value=0x209b;break;
 case 0x0802:*value=8;break;
 case 0x4016:*value=0x80000020;break;
 default:*value=0;
 }
 return true;
}
static bool cpu_query(uint32_t *c,uint32_t *d){++cpu_queries;*c=5;*d=7;return allowed;}
static bool effect(unsigned tag,const struct fmm_memory *m,const struct fat_exit *e){
 assert(m->advanced_ept_info&&m->cs_ar==0x209b&&m->cs_selector==8);
 assert(e->physical==address&&e->reason==48&&e->entry_event==0x80000020);
 ++calls;kind=tag;return allowed;
}
static bool irq_handoff(void){++writes;return allowed;}
bool syle_pci_pt_cpu_mmio(struct syle_pci_pt_failure *failure,const struct fmm_memory *m,const struct fat_exit *e,uint64_t *g,unsigned cpu,const struct syle_pci_pt_access_io *ops){
 (void)failure;(void)ops;
 assert(g==gpr&&!cpu);return effect(200,m,e);
}
static bool irq(const struct fmm_memory *m,const struct fat_exit *e,uint64_t page,uint64_t *g){
 assert(g==gpr&&page==(address&~UINT64_C(4095)));return effect(201,m,e);
}
static bool icr(const struct fmm_memory *m,const struct fat_exit *e){return effect(202,m,e);}
bool syle_bus_hpet_mmio(const struct syle_bus_ap_mmio *ops,const struct fmm_memory *m,const struct fat_exit *e,uint64_t *g){
 assert(ops->clock && ops->pt_address==pt);
 assert(g==gpr);return effect(203,m,e);
}
static bool lapic(const struct fmm_memory *m,const struct fat_exit *e){return effect(204,m,e);}
static const struct syle_uefi_legacy_mmio legacy;
bool syle_uefi_legacy_mmio(const struct fmm_memory *m,const struct fat_exit *e,uint32_t c,uint32_t d,
                          const struct syle_uefi_legacy_mmio *ops){
 assert(c==5&&d==7&&ops==&legacy);return effect(205,m,e);
}
static size_t fetch(uint64_t rip,uint8_t bytes[15]){assert(rip==0x1000);bytes[0]=0xee;return 1;}
static bool pci_cfg(unsigned id,uint64_t *v,unsigned off,unsigned width,bool wr,struct firmware_memory *mem,bool *sync){
 assert(id==5 && off==0x10 && width==1 && wr && !mem);
 *v=69;*sync=false;++calls;kind=SYLE_UEFI_PT_CFG;return allowed;
}
static bool commit(void *ctx,uint32_t field,uint64_t val){(void)ctx;return write(field,val);}
bool syle_vm_ctx_handle_pio(struct syle_vm_handle vm,uint32_t id,uint64_t rip,uint64_t qual,uint32_t len,uint8_t cpl,
                            uint32_t reason,uint64_t *rax,uint64_t rdx,uint64_t ticks,uint64_t rflags,void *ctx,
                            bool (*retire)(void *,uint64_t)){
 assert(vm.owner==gpr && !id && rip==0x1000 && qual==(UINT64_C(0x20)<<16) && len==1 && !cpl &&
        reason==30 && rax==&gpr[0] && rdx==gpr[3] && !ticks && !rflags);
 ++calls;kind=SYLE_UEFI_PIC;return retire(ctx,rip+len);
}
bool fpp_io(struct fpp_state *s,uint64_t g[15],uint64_t rip,unsigned cpl,uint64_t qual,unsigned len,
            uint64_t ep,uint64_t ref,const uint8_t *bytes,unsigned n,bool excl,void *ctx,
            bool (*retire)(void *,uint32_t,uint64_t)){
 assert(s && g==gpr && rip==0x1000 && !cpl && (qual>>16)==0x100 && len==1 && ep==13 && ref==23 &&
        bytes[0]==0xee && n==1 && excl);
 ++calls;kind=SYLE_UEFI_PCI_PM;return retire(ctx,0x681e,rip+len);
}
static void check_port(struct syle_uefi_pio *o,unsigned port,unsigned expected){
 const struct firmware_exit_frame f={.rip=0x1000,.len=1,.q=(uint64_t)port<<16};
 calls=0;assert(syle_uefi_pio_exit(&f,o)&&calls==1&&kind==expected);
}
int main(void){
 uint8_t elcr[2]={0};
 struct fpp_state pm={0};
 const uint64_t epoch=13,ref=23;
 const struct syle_bus_bsp_piix piix={&pm,gpr,&epoch,&ref,true,irq_handoff,read,fetch,commit,trace,number,NULL};
 const struct syle_bus_pt_cfg pci={.address=0x80002810,.fetch=fetch,.config=pci_cfg,.commit=commit};
 struct syle_uefi_pio p={
  .vm={.owner=gpr},.piix=&piix,.pt_cfg=&pci,.read=read,.gpr=gpr,.elcr=elcr,.disk=true,.console=true,.smp=true,.ps2=true,.irq_ready=true,.irq_masked=true,
  .retiring=retiring,.pt_port=pt,.devices=&devices,.write=write,.handle=exec_port,.trace=trace,
 };
 claim_port=true;check_port(&p,0x64,100);claim_port=false;
 check_port(&p,0x64,SYLE_UEFI_PS2);check_port(&p,0x3f8,SYLE_UEFI_ISA);check_port(&p,0x70,SYLE_UEFI_CMOS);
 check_port(&p,0x510,SYLE_UEFI_FWCFG);check_port(&p,0xe0,SYLE_UEFI_PT_PORT);
 gpr[3]=0xcfc;p.pci_address=0x80002810;check_port(&p,0xcfc,SYLE_UEFI_PT_CFG);
 p.pci_address=0x80003810;check_port(&p,0xcfc,SYLE_UEFI_CONSOLE_CFG);
 check_port(&p,0x300,SYLE_UEFI_CONSOLE);check_port(&p,0x22,SYLE_UEFI_IMCR);
 check_port(&p,0x20,SYLE_UEFI_PIC);gpr[0]=0x11;check_port(&p,0x20,SYLE_UEFI_ISA);
 gpr[0]=0x80;check_port(&p,0x43,SYLE_UEFI_PIT2);gpr[0]=0;check_port(&p,0x43,SYLE_UEFI_ISA);
 struct firmware_exit_frame f={.rip=0x1000,.len=1,.q=UINT64_C(0x4d0)<<16};
 check_port(&p,0x100,SYLE_UEFI_PCI_PM);
 writes=reads=0;
 gpr[3]=0x4d0;gpr[0]=0x30;
 assert(!syle_uefi_pio_exit(&f,&p)&&elcr[0]==0&&!writes);
 gpr[0]=0x80;assert(syle_uefi_pio_exit(&f,&p)&&elcr[0]==0x80&&writes==1);
 f.len=16;calls=0;assert(!syle_uefi_pio_exit(&f,&p)&&!calls);
 const struct syle_hpet_clock_io clock={0};
 const struct syle_bus_ap_mmio mmio={.pt_address=pt,.clock=&clock};
 struct syle_uefi_mmio m={.devices=&mmio,
   .caps=UINT64_C(1)<<22,.legacy_pic_quiet=true,.handoff=&handoff,.gpr=gpr,
   .read=read,.cpu_query=cpu_query,.irq_handoff=irq_handoff,
   .irq=irq,.icr=icr,.lapic=lapic,.legacy=&legacy,.trace=trace,.number=number,
 };
 f=(struct firmware_exit_frame){.rip=0x1000,.len=2};
 for(unsigned i=1;i<=18;++i){
  rejected_read=i;reads=calls=0;assert(!syle_uefi_mmio_exit(&f,&m)&&reads==i&&!calls&&!cpu_queries);
 }
 rejected_read=0;
 m.legacy_pic_quiet=false;reads=0;assert(!syle_uefi_mmio_exit(&f,&m)&&!reads);m.legacy_pic_quiet=true;
 address=0xfed00000;assert(syle_uefi_mmio_exit(&f,&m)&&kind==203);
 claim_mmio=true;assert(syle_uefi_mmio_exit(&f,&m)&&kind==200);claim_mmio=false;
 address=0xfec00000;assert(syle_uefi_mmio_exit(&f,&m)&&kind==201);
 address=0xfee00310;assert(syle_uefi_mmio_exit(&f,&m)&&kind==202&&!handoff);
 address=0xfee00020;assert(syle_uefi_mmio_exit(&f,&m)&&kind==205);
 f.rip=UINT64_C(0x8000000000001000);
 writes=0;assert(syle_uefi_mmio_exit(&f,&m)&&kind==201&&writes==1&&handoff);
 m.irq=0;assert(syle_uefi_mmio_exit(&f,&m)&&kind==204);
 puts("UEFI exit routes: PIO precedence, ELCR policy, MMIO snapshot read failures and device order PASS");
}
