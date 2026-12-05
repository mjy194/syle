#include "../core/firmware_vm.h"
#include <assert.h>
#include <stdio.h>
static struct vm_device_state a_devices,b_devices;
static struct firmware_vm a={.devices={.state=&a_devices}},b={.devices={.state=&b_devices}},*selected;
static bool fail_before,fail_after;
static bool disk_pic_entry_ok(const struct firmware_vm *vm,uint64_t flags){assert(vm==selected&&!flags);return true;}
static bool irq_snapshot(struct lei_snapshot *s,uint32_t *primary){*s=(struct lei_snapshot){0};*primary=0;return true;}
static bool rd(uint32_t field,uint64_t *v){
 if(field==0x4002)*v=4;
 else{assert(field==0x4016);*v=UINT64_C(0x80000000)|selected->bsp.legacy_pic.runtime.irq.event.vector;}
 return true;
}
static bool disk_read_field(void *ctx,uint32_t field,uint64_t *v){(void)ctx;return rd(field,v);}
static bool irq_write(void *ctx,uint32_t field,uint64_t v){(void)ctx;(void)field;(void)v;return true;}
bool lpr_before(struct lpr_runtime *r,struct pic_master_04 *p,const struct lei_snapshot *s,void *ctx,gw_read read,gw_write write){
 assert(r==&selected->bsp.legacy_pic.runtime&&p==&selected->devices.state->legacy.master);
 assert(s&&!ctx&&read==disk_read_field&&write==irq_write);
 if(fail_before)return false;
 r->irq.event.phase=LEI_STAGED;r->irq.event.vector=53;return true;
}
bool lpr_after(struct lpr_runtime *r,struct pic_master_04 *p,enum pmg_outcome outcome,uint32_t reason,uint32_t vector,void *ctx,gw_write write){
 assert(r==&selected->bsp.legacy_pic.runtime&&p==&selected->devices.state->legacy.master);
 assert(reason==30&&!vector&&!ctx&&write==irq_write);
 if(fail_after||outcome!=PMG_EXIT)return false;
 r->irq.event.phase=LEI_IDLE;return true;
}
#include "boot/legacy_disk_runtime.h"
#include "adapter.inc"
int main(void){
 for(unsigned which=0;which<2;which++){
  selected=which?&b:&a;struct firmware_vm *peer=which?&a:&b;
  uint64_t old=peer->bsp.legacy_pic.irq5_receipts;bool staged=false,receipt=false;
  fail_before=true;assert(!disk_pic_before(selected,&staged)&&!staged&&!selected->bsp.legacy_pic.window);
  fail_before=false;assert(disk_pic_before(selected,&staged)&&staged&&selected->bsp.legacy_pic.window);
  selected->bsp.legacy_pic.runtime.irq.ticket.source=5;
  assert(!disk_pic_after(selected,false,30,0,&receipt)&&!receipt&&!selected->bsp.legacy_pic.irq5_receipts);
  fail_after=true;assert(!disk_pic_after(selected,true,30,0,&receipt)&&!receipt&&!selected->bsp.legacy_pic.irq5_receipts);
  fail_after=false;assert(disk_pic_after(selected,true,30,0,&receipt)&&receipt&&selected->bsp.legacy_pic.irq5_receipts==1);
  assert(peer->bsp.legacy_pic.irq5_receipts==old);
  receipt=true;assert(disk_pic_after(selected,true,30,0,&receipt)&&!receipt&&selected->bsp.legacy_pic.irq5_receipts==1);
 }
 puts("PIC runtime adapter: VM selection, window/receipt ownership and failed settlement PASS");
}
