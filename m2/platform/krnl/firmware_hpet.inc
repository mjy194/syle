static bool firmware_device_mov(const struct fmm_memory *m,const struct fat_exit *e,
                              const uint64_t *g,struct guest_mmio_mov *mov,uint64_t base){
 static const unsigned indices[]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 if(!host.vmcs_page||e->ds_base||e->es_base||e->ss_base||e->entry_event||
    e->vectoring||(e->blocking&~UINT64_C(8))||e->pending_debug||e->dr7!=0x400)return false;
 uint64_t regs[16];
 for(unsigned i=0;i<16;i++)regs[i]=i==4?e->rsp:g[indices[i]];
 uint8_t bytes[15];
 size_t n=fmm_fetch(m,e->rip,bytes);
 if(!guest_mmio_mov_decode(bytes,n,e->rip,regs,mov))return false;
#ifdef SYLE_M2_WINDOWS
 return (mov->width==4||mov->width==8)&&!(e->physical&(mov->width-1))&&
        fmm_device_access(m,mov->linear,mov->width,mov->write,e->reason,e->qualification,
                          e->linear,e->physical,e->vectoring,base);
#else
 return mov->width==4&&
        fmm_validate(m,mov->linear,4,mov->write,e->reason,e->qualification,e->linear,
                     e->physical,e->vectoring,base,4096);
#endif
}
#ifdef SYLE_M2_WINDOWS
#include "firmware_windows_irq.inc"
#endif
/* Free-running 10 MHz counter. Windows also has a comparator on PIC IRQ3. */
#ifdef SYLE_M2_WINDOWS
#include "firmware_hpet_irq.h"
#endif
static struct {
 uint64_t count;
 uint32_t compare[3];
#ifdef SYLE_M2_WINDOWS
 struct firmware_hpet_irq irq;
#endif
 uint64_t started;
 bool enabled;
} firmware_hpet;
#ifdef SYLE_M2_WINDOWS
static bool firmware_hpet_tick(uint64_t now){
 if(!firmware_hpet.enabled)return true;
 if(now<firmware_hpet.started)return false;
 if(hpet_irq_poll(&firmware_hpet.irq,firmware_hpet.count+now-firmware_hpet.started)){
  return win_irq_line(3,true)&&win_irq_line(3,false)&&pm04_pulse3(&disk_legacy.master,disk_legacy.master.domain);
 }
 return true;
}
#endif
static bool firmware_hpet_register(unsigned off,unsigned width,bool write,uint64_t *value){
#ifdef SYLE_M2_WINDOWS
 win_profile_hpet=true;
#endif
 if((width!=4&&width!=8)||(off&(width-1))||off+width>4096)return false;
 struct lhc_sample sample;
 if(!clock_source.sample(clock_source.ctx,&sample)||sample.epoch!=active_apic.epoch||
    sample.cpu!=clock_source.properties.cpu||sample.tsc<active_apic.reference||
    sample.tsc-active_apic.reference>clock_source.max_gap)return false;
 uint64_t count=firmware_hpet.count;
 if(firmware_hpet.enabled)count+=sample.tsc-firmware_hpet.started;
 uint64_t v=*value;
#ifdef SYLE_M2_WINDOWS
 if(!firmware_hpet_tick(sample.tsc))return false;
#endif
 switch(off){
 case 0:
  if(write)return false;
  v=0x80860201;
  if(width==8)v|=UINT64_C(100000000)<<32;
  break;
 case 4: if(write)return false;v=100000000;break; /* femtoseconds per tick */
 case 0x10:
  if(write){
   if(v&~UINT64_C(1))return false;
   firmware_hpet.count=count;firmware_hpet.started=sample.tsc;firmware_hpet.enabled=v&1;
  }else v=firmware_hpet.enabled;
  break;
 case 0xf0:
  if(write){
   if(firmware_hpet.enabled)return false;
   firmware_hpet.count=(uint32_t)v;
#ifdef SYLE_M2_WINDOWS
   if(firmware_hpet.irq.armed)firmware_hpet.irq.deadline=hpet_next_match((uint32_t)v,firmware_hpet.irq.target);
#endif
  }else v=(uint32_t)count;
  break;
#ifdef SYLE_M2_WINDOWS
 case 0x100:
  if(write)hpet_irq_set_config(&firmware_hpet.irq,(uint32_t)v);
  else v=hpet_irq_config(&firmware_hpet.irq)|(width==8?UINT64_C(8)<<32:0);
  break;
 case 0x104:
  v=8;break;
 case 0x108:
  if(write)hpet_irq_set_match(&firmware_hpet.irq,count,(uint32_t)v);
  else v=firmware_hpet.irq.target;
  break;
#else
 case 0x108:
#endif
 case 0x128:case 0x148:
  if(write)firmware_hpet.compare[(off-0x108)/32]=v;
  else v=firmware_hpet.compare[(off-0x108)/32];
  break;
 case 0x14:case 0x20:case 0x24:case 0xf4:
#ifndef SYLE_M2_WINDOWS
 case 0x100:case 0x104:
#endif
 case 0x120:case 0x140:case 0x124:case 0x144:
 case 0x10c:case 0x12c:case 0x14c:
  if(write&&v)return false;
  v=0;break;
 default:return false;
 }
 if(!write)*value=width==4?(uint32_t)v:v;
 return true;
}
static bool firmware_hpet_mmio(const struct fmm_memory *m,const struct fat_exit *e,uint64_t g[15]){
 static const unsigned indices[]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 struct guest_mmio_mov mov;
 if(!firmware_device_mov(m,e,g,&mov,0xfed00000))return false;
 uint64_t v=mov.store_value;
 if(!firmware_hpet_register(e->physical-0xfed00000,mov.width,mov.write,&v))return false;
 if(!mov.write){
  if(mov.reg==4){if(!wr(0x681c,v))return false;}
  else g[indices[mov.reg]]=v;
 }
 return (!(e->rflags&0x10000)||wr(0x6820,e->rflags&~UINT64_C(0x10000)))&&wr(0x681e,mov.next_rip);
}
