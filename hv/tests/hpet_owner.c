#include "../../hvpp/vm/devices/state.h"
#include "../../hvpp/vm/devices/ioapic.h"
#include "../../hvpp/vm/devices/pic/master.h"
#include "../linux_host_clock_runtime.h"
#include "../../hvpp/vm/hpet_runtime.h"
#include <assert.h>
#include <stdio.h>
struct test_backing {struct vm_device_state *state;struct {struct ioapic io;} ioapic;};
struct firmware_vm {
 struct {struct {uint64_t epoch,reference;} firmware_apic;} bsp;
 struct test_backing *devices;
};
static struct lhcr_source clock_source;
static struct lhc_sample sample;
static unsigned samples,commits;
static bool sample_clock(void *context,struct lhc_sample *out){
 (void)context;samples++;*out=sample;return true;
}
#ifdef SYLE_WINDOWS_GUEST
static bool win_profile_hpet;
static bool firmware_hpet_pulse(void *context){(void)context;assert(0);return false;}
static bool firmware_hpet_tick(struct firmware_vm *vm,uint64_t now){
 struct vm_device_state *d=vm->devices->state;
 return syle_hpet_tick(&d->hpet,&d->hpet_access,&d->hpet_delivery,now,d,firmware_hpet_pulse);
}
static bool tick(void *ctx,uint64_t now){return firmware_hpet_tick(ctx,now);}
#endif
static bool firmware_hpet_access(struct firmware_vm *vm,unsigned off,unsigned width,bool write,uint64_t value,
                                 void *context,bool (*commit)(void*,uint64_t)){
 struct vm_device_state *d=vm->devices->state;
 const struct syle_hpet_clock_io io={
  .source=&clock_source,.epoch=vm->bsp.firmware_apic.epoch,.reference=vm->bsp.firmware_apic.reference,
#ifdef SYLE_WINDOWS_GUEST
  .ctx=vm,.tick=tick,.observed=&win_profile_hpet,
#endif
 };
 return syle_hpet_timed_access(&d->hpet,&d->hpet_access,&io,off,width,write,value,context,commit);
}
static bool commit(void *context,uint64_t value){commits++;*(uint64_t *)context=value;return true;}
int main(void){
 struct vm_device_state da={0},db={0};
 struct test_backing ba={.state=&da},bb={.state=&db};
 struct firmware_vm a={.devices=&ba},b={.devices=&bb};
 hpet_init(&a.devices->state->hpet,false);hpet_init(&b.devices->state->hpet,false);
 a.bsp.firmware_apic.epoch=1;b.bsp.firmware_apic.epoch=2;
 a.bsp.firmware_apic.reference=b.bsp.firmware_apic.reference=100;
 clock_source=(struct lhcr_source){.properties={.cpu=3},.max_gap=100,.sample=sample_clock};
 sample=(struct lhc_sample){.tsc=101,.epoch=2,.cpu=3};uint64_t value=0;
 a.devices->state->hpet_access.failed=true;
 assert(!firmware_hpet_access(&a,0xf0,4,true,77,&value,commit)&&!samples&&!commits);
 assert(firmware_hpet_access(&b,0xf0,4,true,88,&value,commit));
 assert(samples==1&&commits==1&&b.devices->state->hpet.count==88&&a.devices->state->hpet.count==0);
 assert(a.devices->state->hpet_access.failed&&!b.devices->state->hpet_access.failed);
 /* Time admission must use the selected VM's epoch as well as its device. */
 a.devices->state->hpet_access.failed=false;
 assert(!firmware_hpet_access(&a,0xf0,4,true,77,&value,commit)&&commits==1);
 sample.epoch=1;
 assert(firmware_hpet_access(&a,0xf0,4,true,77,&value,commit)&&commits==2);
 assert(a.devices->state->hpet.count==77&&b.devices->state->hpet.count==88);
#ifdef SYLE_WINDOWS_GUEST
 a.devices->state->hpet_access.busy=true;
 assert(!firmware_hpet_tick(&a,102)&&a.devices->state->hpet_access.failed);
 assert(firmware_hpet_tick(&b,102)&&!b.devices->state->hpet_access.failed);
 assert(win_profile_hpet);
#endif
 puts("HPET adapter: explicit VM device/guard/time ownership PASS");
}
