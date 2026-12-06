#include "../../hvpp/vm/devices/pio_adapters.h"
#include "firmware_vm_fixture.h"
#include "../../hvpp/vm/devices/pit/channel2.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct vm_device_state a_devices,b_devices;
VM_TEST_FIXTURE(a,&a_devices); VM_TEST_FIXTURE(b,&b_devices);
#ifdef SYLE_WINDOWS_GUEST
static struct vm_device_state *hpet_device;
static uint64_t hpet_time;
static bool irq_line(struct ioapic *io,unsigned pin,bool high){(void)io;(void)pin;(void)high;assert(false);return false;}
#endif
#include "../../hvpp/vm/bus_legacy.h"
bool syle_bus_tick_hpet(struct vm_device_state *dev,uint64_t now,syle_bus_irq_line line){
#ifdef SYLE_WINDOWS_GUEST
 assert(line==irq_line);hpet_device=dev;hpet_time=now;return true;
#else
 (void)dev;(void)now;(void)line;assert(false);return false;
#endif
}
#include "vm/legacy_disk_runtime.h"
#include "vm/devices/legacy_runtime.h"
static struct syle_legacy_clock clock_for(struct firmware_vm *vm){
 return (struct syle_legacy_clock){.reference=vm->bsp.firmware_apic.reference,.origin=vm->bsp.firmware_apic.clock.timer.origin,
#ifdef SYLE_WINDOWS_GUEST
  .hpet_device=vm->devices->state,.irq_line=irq_line,
#endif
 };
}
static bool disk_tick(struct firmware_vm *vm){
 const struct syle_legacy_clock clock=clock_for(vm);
 return syle_legacy_tick(&vm->devices->state->legacy,vm->devices->state->legacy_ready,&clock);
}
static bool disk_legacy_init(struct firmware_vm *vm){
 const struct syle_legacy_clock clock=clock_for(vm);
#ifdef SYLE_WINDOWS_GUEST
 const uint8_t sources=57;
#else
 const uint8_t sources=49;
#endif
 return syle_legacy_init(&vm->devices->state->legacy,&vm->devices->state->legacy_ready,sources,false,&clock);
}
static bool write_vmcs(void *ctx,uint32_t field,uint64_t value){
 (void)ctx;(void)value;assert(field==0x681e);return true;
}
static void uart_out(struct lpd_domain *d,unsigned reg,uint8_t value){
 uint64_t g[15]={value};g[3]=0x3f8+reg;
 assert(lpd_uart_io(d,g,0x1000,g[3]<<16,1,0,write_vmcs));
}
int main(void){
 struct lpd_domain *x=&a.devices->state->legacy,*y=&b.devices->state->legacy;
 assert(lpd_init(x,(uintptr_t)x)&&lpd_init(y,(uintptr_t)y));
 a.devices->state->legacy_ready=b.devices->state->legacy_ready=true;
 assert(x->uart.irq_context==x&&y->uart.irq_context==y);
 uart_out(x,1,1);uart_out(x,4,8);
 uart_out(y,1,1);uart_out(y,4,8);
 bool accepted=false;
 assert(lpd_send(x,65,&accepted)&&accepted);
 assert(x->master.level4&&!y->master.level4&&x->uart.uart.rc==1&&!y->uart.uart.rc);
 assert(x->uart.irq_context==x&&y->uart.irq_context==y);
 x->failed=true;accepted=false;
 assert(lpd_send(y,66,&accepted)&&accepted&&y->master.level4);
 assert(lpd_valid(y)&&!lpd_valid(x));
 /* Reinitializing one domain must not alter the other's callback or state. */
 assert(lpd_init(x,(uintptr_t)x));
 assert(!x->master.level4&&y->master.level4&&y->uart.uart.rc==1);
 assert(x->uart.irq_context==x&&y->uart.irq_context==y&&lpd_valid(y));
 /* These are C/POD fixtures. Reset their static banks in place: two Windows
  * aggregate temporaries otherwise exceed the host's ordinary stack limit. */
 vm_test_reset(&a,&a_devices);vm_test_reset(&b,&b_devices);memset(&a_devices,0,sizeof a_devices);memset(&b_devices,0,sizeof b_devices);
 a.bsp.firmware_apic.reference=a.bsp.firmware_apic.clock.timer.origin=100;
 b.bsp.firmware_apic.reference=b.bsp.firmware_apic.clock.timer.origin=200;
 assert(disk_tick(&a)&&!a.devices->state->legacy_ready);
 assert(disk_legacy_init(&a)&&disk_legacy_init(&b));
 assert(a.devices->state->legacy.uart.irq_context==&a.devices->state->legacy&&b.devices->state->legacy.uart.irq_context==&b.devices->state->legacy);
#ifdef SYLE_WINDOWS_GUEST
 assert(a.devices->state->legacy.master.sources==57&&hpet_device==b.devices->state&&hpet_time==200);
#else
 assert(a.devices->state->legacy.master.sources==49);
#endif
 assert(!disk_legacy_init(&a));
 a.bsp.firmware_apic.reference+=10000000;
 assert(disk_tick(&a)&&a.devices->state->legacy.timer.tick==LPIT_HZ&&!b.devices->state->legacy.timer.tick);
#ifdef SYLE_WINDOWS_GUEST
 assert(hpet_device==a.devices->state&&hpet_time==10000100);
#endif
 a.bsp.firmware_apic.reference=99;
 assert(!disk_tick(&a)&&disk_tick(&b));
 assert(a.devices->state->legacy.timer.tick==LPIT_HZ&&!b.devices->state->legacy.timer.tick);
 puts("legacy VM ownership: UART callback/PIC isolation, failed peer and reinit PASS");
}
