#include "../../hvpp/vm/devices/pio_adapters.h"
#include "../core/firmware_vm.h"
#include "../../hvpp/vm/devices/pit/channel2.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct firmware_vm a,b;
#ifdef SYLE_M2_WINDOWS
static struct firmware_vm *hpet_vm;
static uint64_t hpet_time;
static bool firmware_hpet_tick(struct firmware_vm *vm,uint64_t now){hpet_vm=vm;hpet_time=now;return true;}
#endif
#include "adapter.inc"
static bool write_vmcs(void *ctx,uint32_t field,uint64_t value){
 (void)ctx;(void)value;assert(field==0x681e);return true;
}
static void uart_out(struct lpd_domain *d,unsigned reg,uint8_t value){
 uint64_t g[15]={value};g[3]=0x3f8+reg;
 assert(lpd_uart_io(d,g,0x1000,g[3]<<16,1,0,write_vmcs));
}
int main(void){
 struct lpd_domain *x=&a.devices.legacy,*y=&b.devices.legacy;
 assert(lpd_init(x,(uintptr_t)x)&&lpd_init(y,(uintptr_t)y));
 a.devices.legacy_ready=b.devices.legacy_ready=true;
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
 memset(&a,0,sizeof a);memset(&b,0,sizeof b);
 a.bsp.firmware_apic.reference=a.bsp.firmware_apic.clock.timer.origin=100;
 b.bsp.firmware_apic.reference=b.bsp.firmware_apic.clock.timer.origin=200;
 assert(disk_tick(&a)&&!a.devices.legacy_ready);
 assert(disk_legacy_init(&a)&&disk_legacy_init(&b));
 assert(a.devices.legacy.uart.irq_context==&a.devices.legacy&&b.devices.legacy.uart.irq_context==&b.devices.legacy);
#ifdef SYLE_M2_WINDOWS
 assert(a.devices.legacy.master.sources==57&&hpet_vm==&b&&hpet_time==200);
#else
 assert(a.devices.legacy.master.sources==49);
#endif
 assert(!disk_legacy_init(&a));
 a.bsp.firmware_apic.reference+=10000000;
 assert(disk_tick(&a)&&a.devices.legacy.timer.tick==LPIT_HZ&&!b.devices.legacy.timer.tick);
#ifdef SYLE_M2_WINDOWS
 assert(hpet_vm==&a&&hpet_time==10000100);
#endif
 a.bsp.firmware_apic.reference=99;
 assert(!disk_tick(&a)&&disk_tick(&b));
 assert(a.devices.legacy.timer.tick==LPIT_HZ&&!b.devices.legacy.timer.tick);
 puts("legacy VM ownership: UART callback/PIC isolation, failed peer and reinit PASS");
}
