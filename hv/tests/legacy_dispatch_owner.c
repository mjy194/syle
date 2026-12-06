#include "../../hvpp/vm/devices/pio_adapters.h"
#include "../../hvpp/vm/bsp_clock.h"
#include "../../hvpp/vm/devices/legacy_runtime.h"
#include "../../hvpp/vm/devices/legacy_adapters.h"
#include "firmware_vm_fixture.h"
#include <assert.h>
#include <stdio.h>
static struct vm_device_state a_devices,b_devices;
VM_TEST_FIXTURE(a,&a_devices); VM_TEST_FIXTURE(b,&b_devices); static struct firmware_vm *selected;
static unsigned operation,fail,fetches,ticks,writes;
static bool db;
static uint8_t opcode;
static size_t isa_fetch(void *ctx,uint64_t rip,uint8_t bytes[15]){assert(ctx==selected&&rip==0x1000);fetches++;bytes[0]=fail==1?0x90:opcode;return 1;}
static bool irq_identity(void){return fail!=2;}
bool syle_bsp_clock_sync(struct firmware_vcpu_execution *cpu,struct ftsc_state *tsc,struct fpm_state *pm,
                         const struct syle_bsp_clock_sync_ops *ops){
 assert(cpu==&selected->bsp&&tsc==&selected->tsc&&pm==&selected->devices->state->pci.pm&&ops->irq_identity==irq_identity);
 cpu->firmware_apic.reference=100+ticks;
 return fail!=3;
}
bool syle_legacy_tick(struct vm_device_state *dev,const struct fct_state *clock,syle_legacy_irq_line irq){
 assert(dev==selected->devices->state&&clock==&selected->bsp.firmware_apic&&!irq);
 assert(clock->reference==100+ticks);ticks++;return fail!=4;
}
static bool irq_write(void *ctx,uint32_t field,uint64_t value){assert(!ctx&&field==0x681e&&value==0x1001);writes++;return fail!=5;}
bool syle_uart_outs(struct firmware_memory *mem,struct lpd_domain *isa,const struct syle_uart_io *io,uint64_t *g,uint64_t rip,uint64_t q,unsigned len){assert(mem==selected->memory&&isa==&selected->devices->state->legacy&&io->ctx==selected&&io->write==irq_write&&g==selected->bsp.native.gpr&&rip==0x1000&&(q&16)&&len==1);operation=1;return true;}
bool syle_uart_io(struct firmware_memory *mem,struct lpd_domain *isa,const struct syle_uart_io *io,uint64_t *g,uint64_t rip,uint64_t q,unsigned len){assert(mem==selected->memory&&isa==&selected->devices->state->legacy&&io->ctx==selected&&io->write==irq_write&&g==selected->bsp.native.gpr&&rip==0x1000&&q>>16==0x3f8&&len==1);operation=2;return true;}
bool lp80_io(struct lp80_state *s,const uint64_t g[15],uint64_t rip,unsigned cpl,uint64_t reason,uint64_t q,unsigned len,void *ctx,bool(*write)(void*,uint32_t,uint64_t)){
 assert(s==&selected->devices->state->post&&g==selected->bsp.native.gpr&&rip==0x1000&&!cpl&&reason==30&&q>>16==0x80&&len==1&&!ctx&&write==irq_write);operation=3;return true;
}
bool lpd_pit_io(struct lpd_domain *d,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len,uint64_t tick,void *ctx,bool(*write)(void*,uint32_t,uint64_t)){
 assert(d==&selected->devices->state->legacy&&g==selected->bsp.native.gpr&&rip==0x1000&&q>>16==0x40&&len==1&&tick==77&&!ctx&&write==irq_write);operation=4;return true;
}
bool syle_pic_route(struct firmware_vcpu_execution *cpu,struct vm_device_state *dev,const struct syle_pic_io *io,uint64_t caps,bool intercept_db){assert(cpu==&selected->bsp&&dev==selected->devices->state&&io->identity==irq_identity&&caps==123&&intercept_db==db);operation=5;if(fail==6)return false;cpu->legacy_pic.active=true;return true;}
bool lpd_ports(struct lpd_domain *d,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len,uint64_t flags,void *ctx,bool(*write)(void*,uint32_t,uint64_t)){
 assert(d==&selected->devices->state->legacy&&g==selected->bsp.native.gpr&&rip==0x1000&&q>>16==0x20&&len==1&&flags==2&&!ctx&&write==irq_write);operation=6;return true;
}
#include "vm/legacy_disk_runtime.h"
#include "vm/devices/legacy_dispatch.h"
static bool disk_legacy_io(struct firmware_vm *vm,uint64_t primary_caps,bool intercept_db,uint64_t rip,uint64_t q,unsigned len,uint64_t flags){
 const struct syle_uart_io uart={.ctx=vm,.fetch=isa_fetch,.write=irq_write};
 const struct syle_pic_io pic={.identity=irq_identity,.write=irq_write};
 const struct syle_bsp_clock_sync_ops clock={.irq_identity=irq_identity};
 const struct syle_legacy_dispatch io={vm->memory,&vm->bsp,vm->devices->state,&uart,&pic,
  &vm->tsc,&clock,NULL};
 return syle_legacy_dispatch_io(&io,primary_caps,intercept_db,rip,q,len,flags);
}
static bool run(unsigned port,unsigned bits){opcode=bits&8?0xec:0xee;return disk_legacy_io(selected,123,db,0x1000,((uint64_t)port<<16)|bits,1,2);}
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
  reset(&a);fail=failure;assert(!run(0x80,0)&&!operation&&!writes&&fetches==1&&ticks==(failure==4));
 }
 puts("Legacy dispatch: explicit VM/device/register selection, route policy and pre-dispatch failures PASS");
}
