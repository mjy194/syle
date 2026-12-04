static bool firmware_device_mov(const struct fmm_memory *m,const struct fat_exit *e,
                              const uint64_t *g,struct guest_mmio_mov *mov,uint64_t base,
                              unsigned max_width){
 static const unsigned indices[]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 if(!host_pool.bsp.host.vmcs.page||e->ds_base||e->es_base||e->ss_base||e->entry_event||
    e->vectoring||(e->blocking&~UINT64_C(8))||e->pending_debug||e->dr7!=0x400)return false;
 uint64_t regs[16];
 for(unsigned i=0;i<16;i++)regs[i]=i==4?e->rsp:g[indices[i]];
 uint8_t bytes[15];
 size_t n=fmm_fetch(m,e->rip,bytes);
 if(!guest_mmio_mov_decode(bytes,n,e->rip,regs,mov))return false;
 /* Width belongs to the addressed device, not the Guest OS profile. Check
  * before memory validation, which may commit page-table A/D updates. */
 if((max_width!=4&&max_width!=8)||(mov->width!=4&&mov->width!=8)||
    mov->width>max_width||(e->physical&(mov->width-1)))return false;
 return fmm_device_access(m,mov->linear,mov->width,mov->write,e->reason,e->qualification,
                          e->linear,e->physical,e->vectoring,base);
}
#ifdef SYLE_WINDOWS_GUEST
#include "firmware_windows_irq.inc"
#endif
/* Time admission and IRQ routing stay in the execution adapter. */
#ifdef SYLE_WINDOWS_GUEST
struct firmware_hpet_route {
 struct ioapic *ioapic;
 struct pic_master_04 *pic;
 struct hpet_delivery *delivery;
};
static bool firmware_hpet_pulse(void *context){
 struct firmware_hpet_route *route=context;
 struct hpet_delivery *d=route->delivery;
 if(d->failed||!d->busy)return false;
 if(!ioapic_set_irq(route->ioapic,3,true)||d->failed||!d->busy)return false;
 if(!ioapic_set_irq(route->ioapic,3,false)||d->failed||!d->busy)return false;
 return pm04_pulse3(route->pic,route->pic->domain)&&!d->failed&&d->busy;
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
static bool firmware_hpet_commit_write(void *context,uint32_t field,uint64_t value){
 struct hpet_access_guard *guard=context;
 return guard&&!guard->failed&&guard->busy&&wr(field,value)&&!guard->failed&&guard->busy;
}
struct firmware_hpet_instruction {
 const struct guest_mmio_mov *mov;
 const struct fat_exit *exit;
 uint64_t *gpr;
 struct hpet_access_guard *guard;
};
static bool firmware_hpet_commit_native(void *context,uint64_t value){
 static const unsigned indices[]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 struct firmware_hpet_instruction *c=context;
 if(!c->mov->write&&c->mov->reg==4&&!firmware_hpet_commit_write(c->guard,0x681c,value))return false;
 if(!vmx_retire(c->exit->rflags,c->exit->blocking,c->mov->next_rip,
    &c->guard->failed,&c->guard->busy,
    c->guard,firmware_hpet_commit_write))return false;
 if(!c->mov->write&&c->mov->reg!=4)c->gpr[indices[c->mov->reg]]=value;
 return true;
}
static bool firmware_hpet_mmio(const struct fmm_memory *m,const struct fat_exit *e,uint64_t g[15]){
 struct guest_mmio_mov mov;
 if(!firmware_device_mov(m,e,g,&mov,0xfed00000,8))return false;
 struct firmware_hpet_instruction context={&mov,e,g,&firmware_vm.devices.state->hpet_access};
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
                                 &context,firmware_hpet_commit_native);
 }
 return firmware_hpet_access(&firmware_vm,off,mov.width,mov.write,mov.store_value,
                             &context,firmware_hpet_commit_native);
}
