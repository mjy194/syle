#include "../../hvpp/vm/devices/pio_adapters.h"
#include "firmware_vm_fixture.h"
#include <assert.h>
#include <stdio.h>
static struct vm_device_state a_devices,b_devices;
VM_TEST_FIXTURE(a,&a_devices); VM_TEST_FIXTURE(b,&b_devices); static struct firmware_vm *selected;
static unsigned operation,fail,fetches,ticks,writes;
static bool db;
static size_t vm_instruction_fetch(struct firmware_vm *vm,uint64_t rip,uint8_t bytes[15]){assert(vm==selected&&rip==0x1000);fetches++;bytes[0]=0xec;return 1;}
static bool vmx_scalar_io_encoding(uint64_t q,unsigned len,const uint8_t *b,unsigned n){(void)q;assert(len==1&&n==1&&b[0]==0xec);return fail!=1;}
static bool irq_identity(void){return fail!=2;}
static bool vm_clock_sync(struct firmware_vm *vm){assert(vm==selected);return fail!=3;}
static bool disk_tick(struct firmware_vm *vm){assert(vm==selected);ticks++;return fail!=4;}
static bool irq_write(void *ctx,uint32_t field,uint64_t value){assert(!ctx&&field==0x681e&&value==0x1001);writes++;return fail!=5;}
static bool disk_uart_outs(struct firmware_vm *vm,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){assert(vm==selected&&g==vm->bsp.native.gpr&&rip==0x1000&&(q&16)&&len==1);operation=1;return true;}
static bool disk_uart_io(struct firmware_vm *vm,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){assert(vm==selected&&g==vm->bsp.native.gpr&&rip==0x1000&&q>>16==0x3f8&&len==1);operation=2;return true;}
bool lp80_io(struct lp80_state *s,const uint64_t g[15],uint64_t rip,unsigned cpl,uint64_t reason,uint64_t q,unsigned len,void *ctx,bool(*write)(void*,uint32_t,uint64_t)){
 assert(s==&selected->devices->state->post&&g==selected->bsp.native.gpr&&rip==0x1000&&!cpl&&reason==30&&q>>16==0x80&&len==1&&!ctx&&write==irq_write);operation=3;return true;
}
bool lpd_pit_io(struct lpd_domain *d,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len,uint64_t tick,void *ctx,bool(*write)(void*,uint32_t,uint64_t)){
 assert(d==&selected->devices->state->legacy&&g==selected->bsp.native.gpr&&rip==0x1000&&q>>16==0x40&&len==1&&tick==77&&!ctx&&write==irq_write);operation=4;return true;
}
static bool disk_pic_route(struct firmware_vm *vm,uint64_t caps,bool intercept_db){assert(vm==selected&&caps==123&&intercept_db==db);operation=5;if(fail==6)return false;vm->bsp.legacy_pic.active=true;return true;}
bool lpd_ports(struct lpd_domain *d,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len,uint64_t flags,void *ctx,bool(*write)(void*,uint32_t,uint64_t)){
 assert(d==&selected->devices->state->legacy&&g==selected->bsp.native.gpr&&rip==0x1000&&q>>16==0x20&&len==1&&flags==2&&!ctx&&write==irq_write);operation=6;return true;
}
#include "vm/legacy_disk_runtime.h"
#include "vm/devices/legacy_dispatch.h"
static size_t isa_fetch(void *ctx,uint64_t rip,uint8_t bytes[15]){return vm_instruction_fetch(ctx,rip,bytes);}
static bool isa_clock_sync(void *ctx){return vm_clock_sync(ctx);}
static bool isa_tick(void *ctx){return disk_tick(ctx);}
static bool isa_uart_outs(void *ctx,uint64_t *g,uint64_t rip,uint64_t q,unsigned len){return disk_uart_outs(ctx,g,rip,q,len);}
static bool isa_uart_io(void *ctx,uint64_t *g,uint64_t rip,uint64_t q,unsigned len){return disk_uart_io(ctx,g,rip,q,len);}
static bool isa_pic_route(void *ctx,uint64_t caps,bool intercept_db){return disk_pic_route(ctx,caps,intercept_db);}
static bool disk_legacy_io(struct firmware_vm *vm,uint64_t primary_caps,bool intercept_db,uint64_t rip,uint64_t q,unsigned len,uint64_t flags){
 const struct syle_legacy_dispatch io={
  .ctx=vm,.isa=&vm->devices->state->legacy,.post=&vm->devices->state->post,
  .gpr=vm->bsp.native.gpr,.pic_active=&vm->bsp.legacy_pic.active,
  .fetch=isa_fetch,.scalar=vmx_scalar_io_encoding,.irq_identity=irq_identity,.clock_sync=isa_clock_sync,
  .tick=isa_tick,.write=irq_write,.uart_outs=isa_uart_outs,.uart_io=isa_uart_io,.pic_route=isa_pic_route,
 };
 return syle_legacy_dispatch_io(&io,primary_caps,intercept_db,rip,q,len,flags);
}
static bool run(unsigned port,unsigned bits){return disk_legacy_io(selected,123,db,0x1000,((uint64_t)port<<16)|bits,1,2);}
static void reset(struct firmware_vm *vm){selected=vm;vm_test_reset(vm,vm==&a?&a_devices:&b_devices);*vm->devices->state=(struct vm_device_state){0};vm->devices->state->legacy.timer.tick=77;operation=fail=fetches=ticks=writes=0;}
int main(void){
 for(unsigned which=0;which<2;which++)for(unsigned policy=0;policy<2;policy++){
  reset(which?&b:&a);db=policy;
  assert(run(0x3f8,16)&&operation==1);assert(run(0x3f8,0)&&operation==2);
  assert(run(0x80,0)&&operation==3);assert(run(0x40,0)&&operation==4);
  selected->bsp.native.gpr[0]=0x1234;
  assert(run(0x2f8,8)&&selected->bsp.native.gpr[0]==0x12ff);
  selected->bsp.native.gpr[0]=0x1234;fail=5;
  assert(!run(0x2f8,8)&&selected->bsp.native.gpr[0]==0x1234);fail=0;
  assert(!run(0x20,0));selected->bsp.native.gpr[0]=0x11;fail=6;
  assert(!run(0x20,0)&&!selected->bsp.legacy_pic.active);fail=0;
  assert(run(0x20,0)&&operation==6&&selected->bsp.legacy_pic.active);
 }
 for(unsigned failure=1;failure<=4;failure++){
  reset(&a);fail=failure;assert(!run(0x80,0)&&!operation&&!writes&&fetches==1);
 }
 puts("Legacy dispatch: explicit VM/device/register selection, route policy and pre-dispatch failures PASS");
}
