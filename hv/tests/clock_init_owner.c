#include "firmware_vm_fixture.h"
#include "../linux_host_clock_runtime.h"
#include <assert.h>
#include <stdio.h>
VM_TEST_FIXTURE(a,0); VM_TEST_FIXTURE(b,0);
static struct lhcr_source clock_source;
static unsigned failure,samples,starts;
static bool sample(void *ctx,struct lhc_sample *s){assert(ctx==&clock_source);samples++;*s=(struct lhc_sample){.tsc=100,.epoch=failure==6?8:7,.cpu=failure==5?4:3};return failure!=4;}
static bool linux_host_clock_native_source(struct lhcr_source *s){
 assert(s==&clock_source);*s=(struct lhcr_source){.ctx=s,.sample=failure==3?0:sample,.max_gap=failure==7?0:1000};
 s->properties.hz=failure==2?1:10000000;s->properties.cpu=3;s->properties.epoch=7;s->properties.verified=s->properties.invariant=true;return failure!=1;
}
#ifdef SYLE_FAST_REFERENCE
#define FW_CPU_COUNT 12
static bool m2_hv_ref_start(struct lhcr_source *s,uint64_t ref){assert(s==&clock_source&&ref==100);starts++;return failure!=8;}
#endif
#include "../../hvpp/vm/bsp_clock.h"
static bool clock_init(struct firmware_vm *vm){
 bool (*start)(struct lhcr_source *,uint64_t)=0;
#ifdef SYLE_FAST_REFERENCE
 if(FW_CPU_COUNT>8)start=m2_hv_ref_start;
#endif
 return syle_bsp_clock_init(&vm->bsp.firmware_apic,&clock_source,linux_host_clock_native_source,start);
}
static void reset(struct firmware_vm *vm){vm_test_reset(vm,0);vm->bsp.firmware_apic.epoch=91;vm->bsp.firmware_apic.reference=92;samples=starts=0;failure=0;}
int main(void){
 for(unsigned which=0;which<2;which++){
  struct firmware_vm *vm=which?&b:&a;reset(vm);assert(clock_init(vm));
  assert(vm->bsp.firmware_apic.epoch==7&&vm->bsp.firmware_apic.reference==100&&vm->bsp.firmware_apic.clock.timer.ready);
  assert(!clock_init(vm)&&vm->bsp.firmware_apic.clock.timer.origin==100);
 }
 for(unsigned fail=1;fail<=8;fail++){
#ifndef SYLE_FAST_REFERENCE
  if(fail==8)continue;
#endif
  reset(&a);failure=fail;b.bsp.firmware_apic.reference=999;
  assert(!clock_init(&a)&&a.bsp.firmware_apic.epoch==91&&a.bsp.firmware_apic.reference==92);
  assert(!a.bsp.firmware_apic.clock.timer.ready&&b.bsp.firmware_apic.reference==999);
  if(fail<=3)assert(!samples);
  if(fail<=6)assert(!starts);
 }
 reset(&a);a.bsp.firmware_apic.clock.timer.terminal=true;
 assert(!clock_init(&a)&&a.bsp.firmware_apic.clock.timer.terminal&&a.bsp.firmware_apic.epoch==91);
 puts("Clock init: VM ownership, sample identity, success publication and retained terminal state PASS");
}
