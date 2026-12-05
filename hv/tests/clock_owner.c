#include "firmware_vm_fixture.h"
#include "../linux_host_clock_runtime.h"
#include "../firmware_timer_irq_session_import.h"
#include <assert.h>
#include <stdio.h>
static struct vm_device_state a_devices,b_devices;
VM_TEST_FIXTURE(a,&a_devices); VM_TEST_FIXTURE(b,&b_devices); static struct firmware_vm *selected;
static struct lhcr_source clock_source;
static struct {struct {struct {struct {uint64_t page;} vmcs;} host;} bsp;} host_pool;
static unsigned failure,samples,timer_calls,route_calls,pm_calls,stops;
static bool sample(void *ctx,struct lhc_sample *s){assert(ctx==selected);samples++;*s=(struct lhc_sample){.tsc=100,.epoch=7,.cpu=3};if(failure==2)s->cpu++;if(failure==3)s->epoch++;return failure!=1;}
static bool irq_identity(void){return failure!=5;}
static bool observation_start(void){return true;}
static void observation_finish(void){stops++;}
static void log_text(const char *s){(void)s;}
static void log_hex(uint64_t v){(void)v;}
bool ftsc_sample(struct ftsc_state *s,uint64_t domain,uint64_t epoch,uint32_t cpu,uint64_t ref){assert(s==&selected->tsc&&domain==123&&epoch==7&&cpu==3&&ref==100);return failure!=4;}
bool ftirt_sample(struct ftirt_route *r,uint64_t ref,void *ctx,ftirt_legacy legacy){assert(r==&selected->bsp.irq_route&&ref==100&&!ctx&&!legacy);route_calls++;return failure!=6;}
bool ftis_import(struct ftis_session *s,struct ftirt_route *r,struct ft100 *t,uint64_t domain,uint64_t vmcs,uint64_t epoch,uint64_t ref,bool safe){assert(s==&selected->bsp.irq_session&&r==&selected->bsp.irq_route&&t==&selected->bsp.firmware_apic.clock.timer);assert(domain==123&&vmcs==123&&epoch==7&&ref==100&&safe);s->ready=true;return true;}
enum ft100_result ft100_sample(struct ft100 *s,uint64_t epoch,uint64_t ref,uint32_t *current){assert(s==&selected->bsp.firmware_apic.clock.timer&&epoch==7&&ref==100&&!current);timer_calls++;return failure==7?FT100_BAD:FT100_OK;}
bool fpm_sample(struct fpm_state *s,uint64_t epoch,uint64_t ref){assert(s==&selected->devices->state->pci.pm&&epoch==7&&ref==100);pm_calls++;return failure!=8;}
void fti_quarantine(struct fti_owner *s){assert(s==&selected->bsp.irq_session.owner);}
#include "../../hvpp/vm/bsp_clock.h"
static bool vm_clock_sync(struct firmware_vm *vm){
 const struct syle_bsp_clock_sync_ops ops={
  .source=&clock_source,.domain=host_pool.bsp.host.vmcs.page,
#ifdef SYLE_WINDOWS_GUEST
  .irq_runtime_active=vm->interrupts.active,
#endif
  .irq_identity=irq_identity,.observation_start=observation_start,.observation_finish=observation_finish,
  .trace_text=log_text,.trace_hex=log_hex,
 };
 return syle_bsp_clock_sync(&vm->bsp,&vm->tsc,&vm->devices->state->pci.pm,&ops);
}
static void reset(struct firmware_vm *vm){selected=vm;vm_test_reset(vm,vm==&a?&a_devices:&b_devices);*vm->devices->state=(struct vm_device_state){0};samples=timer_calls=route_calls=pm_calls=stops=0;failure=0;
 clock_source=(struct lhcr_source){.ctx=vm,.sample=sample};clock_source.properties.cpu=3;clock_source.properties.epoch=7;clock_source.properties.hz=10000000;clock_source.properties.verified=clock_source.properties.invariant=true;
 vm->tsc.ready=true;vm->tsc.cpu=3;vm->tsc.epoch=7;vm->devices->state->pci.pm.ready=true;host_pool.bsp.host.vmcs.page=123;
}
int main(void){
 for(unsigned which=0;which<2;which++)for(unsigned route=0;route<2;route++){
  reset(which?&b:&a);selected->bsp.irq_session.ready=route;
  assert(vm_clock_sync(selected)&&samples==1&&pm_calls==1&&route_calls==route&&timer_calls==!route);
  assert(selected->bsp.firmware_apic.reference==100&&!stops);
 }
 for(unsigned fail=1;fail<=8;fail++){
  reset(&a);failure=fail;a.bsp.irq_session.ready=fail==5||fail==6;
  b.bsp.firmware_apic.reference=999;b.bsp.firmware_apic.failed=false;
  assert(!vm_clock_sync(&a)&&a.bsp.firmware_apic.failed&&stops==1);
  assert(b.bsp.firmware_apic.reference==999&&!b.bsp.firmware_apic.failed);
  unsigned old=samples;assert(!vm_clock_sync(&a)&&samples==old);
 }
 reset(&b);b.bsp.firmware_apic.clock.timer=(struct ft100){.lvt=0x20020,.initial=10000000,.divisor=1,.armed=true};
 assert(vm_clock_sync(&b)&&b.bsp.irq_session.ready&&!timer_calls&&pm_calls==1);
#ifdef SYLE_WINDOWS_GUEST
 reset(&b);b.bsp.irq_session.ready=true;b.bsp.irq_session.owner.masked=true;b.interrupts.active=true;failure=5;
 assert(vm_clock_sync(&b)&&route_calls==1);
 reset(&b);b.bsp.irq_session.ready=true;b.bsp.irq_session.owner.masked=true;a.interrupts.active=true;failure=5;
 assert(!vm_clock_sync(&b)&&!route_calls);
#endif
 reset(&a);a.tsc.epoch=8;assert(!vm_clock_sync(&a)&&a.bsp.firmware_apic.failed&&!timer_calls&&!pm_calls);
 puts("Clock sync: selected VM timer/TSC/PM/route and failure isolation PASS");
}
