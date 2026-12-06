#include "../../hvpp/vm/devices/legacy_adapters.h"
#include "firmware_vm_fixture.h"
#include <assert.h>
#include <stdio.h>
static struct vm_device_state a_devices,b_devices;
VM_TEST_FIXTURE(a,&a_devices); VM_TEST_FIXTURE(b,&b_devices); static struct firmware_vm *selected;
static unsigned writes,failure;
static bool recurse,intercept_db;
static uint64_t bitmap;
static unsigned reads;
static bool disk_pic_route(struct firmware_vm*,uint64_t,bool);
static bool rd(uint32_t field,uint64_t *value){
 assert(field==0x4004);reads++;*value=bitmap;
 if(failure==6)assert(!disk_pic_route(selected,123,intercept_db));
 if(failure==7)selected->bsp.legacy_pic.route_busy=false;
 return failure!=5;
}
static bool irq_identity(void){return true;}
bool flq_pic_quiet(const struct lpic_state *s){assert(s==&selected->devices->state->pic);return true;}
bool lpd_valid(const struct lpd_domain *d){assert(d==&selected->devices->state->legacy);return true;}
bool lpd_entry_ok(const struct lpd_domain *d,uint64_t flags){assert(d==&selected->devices->state->legacy);return flags==0;}
bool lpr_init(struct lpr_runtime *r,const struct pic_master_04 *p,uint64_t cap){
 assert(p==&selected->devices->state->legacy.master&&cap==123&&r!=&selected->bsp.legacy_pic.runtime);
 *r=(struct lpr_runtime){.ready=true};return failure!=1;
}
bool fag_lint0_route_enable(struct fag_state *s){
 assert(s!=&selected->bsp.firmware_apic.device);
 s->lint0_extint_routed=true;s->lint0_extint_deasserted=false;s->apic.lvt[3]=0x700;s->apic.irq.svr=0x100;return failure!=2;
}
static bool irq_write(void *ctx,uint32_t field,uint64_t value){
 (void)ctx;assert(field==0x4004);
 assert(value==((bitmap&~UINT64_C(0xa))|0x40u|(intercept_db?2u:0)));
 writes++;
 assert(!selected->bsp.legacy_pic.active&&!selected->bsp.firmware_apic.device.lint0_extint_routed);
 assert(!selected->bsp.legacy_pic.runtime.ready&&selected->devices->state->legacy.slave.master==7);
 if(recurse)assert(!disk_pic_route(selected,123,intercept_db));
 return failure!=3;
}
static void log_text(const char *text){(void)text;}
#include "vm/legacy_disk_runtime.h"
static bool disk_pic_route(struct firmware_vm *vm,uint64_t primary_caps,bool intercept_db){
 const struct syle_pic_io io={.identity=irq_identity,.rd=rd,.write=irq_write,.log=log_text};
 return syle_pic_route(&vm->bsp,vm->devices->state,&io,primary_caps,intercept_db);
}
static bool disk_pic_entry_ok(const struct firmware_vm *vm,uint64_t flags){
 return syle_pic_entry_ok(&vm->bsp,vm->devices->state,flags);
}
static void reset(struct firmware_vm *vm){
 vm_test_reset(vm,vm==&a?&a_devices:&b_devices);*vm->devices->state=(struct vm_device_state){0};selected=vm;writes=failure=0;recurse=false;intercept_db=true;bitmap=0x500a;reads=0;
 vm->devices->state->legacy_ready=true;vm->bsp.irq_session.ready=true;vm->bsp.irq_session.owner.masked=true;
 vm->devices->state->legacy.slave.master=7;vm->devices->state->pic.master=8;
}
int main(void){
 for(unsigned policy=0;policy<2;policy++)for(unsigned vm=0;vm<2;vm++){
  reset(vm?&b:&a);intercept_db=policy;assert(disk_pic_route(selected,123,intercept_db)&&writes==1);
  assert(selected->bsp.legacy_pic.active&&selected->devices->state->legacy.slave.master==255&&disk_pic_entry_ok(selected,0));
  assert(disk_pic_route(selected,123,intercept_db)&&writes==1);
 }
 for(unsigned reason=1;reason<=4;reason++){
  reset(&a);failure=reason;recurse=reason==4;
  assert(!disk_pic_route(&a,123,intercept_db));
  assert(!a.bsp.legacy_pic.active&&!a.bsp.firmware_apic.device.lint0_extint_routed&&!a.bsp.legacy_pic.runtime.ready);
  assert(a.devices->state->legacy.slave.master==7&&!a.bsp.legacy_pic.route_busy);
  assert(a.bsp.legacy_pic.route_failed==(reason>=3)&&writes==(reason>=3));
  assert(!disk_pic_entry_ok(&a,0)&&b.bsp.legacy_pic.active);
  if(reason>=3){assert(!disk_pic_route(&a,123,intercept_db)&&writes==1);assert(!firmware_vcpu_entry_events_valid(&a.bsp));}
 }
 reset(&a);failure=5;
 assert(!disk_pic_route(&a,123,true)&&reads==1&&!writes&&!a.bsp.legacy_pic.route_failed&&!a.bsp.legacy_pic.route_busy);
 failure=0;assert(disk_pic_route(&a,123,true));
 reset(&a);bitmap=UINT64_C(1)<<32;
 assert(!disk_pic_route(&a,123,true)&&!writes&&!a.bsp.legacy_pic.active);
 for(unsigned reason=6;reason<=7;reason++){
  reset(&a);failure=reason;
  assert(!disk_pic_route(&a,123,true)&&reads==1&&!writes);
  assert(a.bsp.legacy_pic.route_failed&&!a.bsp.legacy_pic.route_busy&&!a.bsp.legacy_pic.active);
  assert(a.devices->state->legacy.slave.master==7&&!a.bsp.legacy_pic.runtime.ready&&!a.bsp.firmware_apic.device.lint0_extint_routed);
  failure=0;assert(!disk_pic_route(&a,123,true)&&reads==1&&!writes);
  assert(!firmware_vcpu_entry_events_valid(&a.bsp));
 }
 puts("PIC route: selected VM, final publication, preparation/write failure retention, reentry and no replay PASS");
}
