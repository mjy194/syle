#include "../core/firmware_vm.h"
#include <assert.h>
#include <stdio.h>
static struct firmware_vm a,b;
#include "adapter.inc"
static void prepare(struct firmware_vm *vm,unsigned vector){
 guest_apic_init(&vm->bsp.lapic,0);
 assert(lapic_write(&vm->bsp.lapic.irq,0x80f,0x1ff));
 ioapic_init_guest(&vm->devices.ioapic.io,win_io_enqueue,vm);
 vm->devices.ioapic.io.pins[5].low=0x8000|vector;
 assert(pm04_init_sources(&vm->devices.legacy.master,(uintptr_t)vm,0,false,57));
 vm->devices.legacy_ready=true;
}
static bool pending(struct firmware_vm *vm,unsigned vector){
 return (vm->bsp.lapic.irq.irr[vector/32]&(1u<<(vector%32)))!=0;
}
int main(void){
 prepare(&a,0x51);prepare(&b,0x61);
 assert(persistent_irq(&a,true));
 assert(a.devices.legacy.master.level5&&!b.devices.legacy.master.level5);
 assert(pending(&a,0x51)&&!pending(&b,0x51)&&!pending(&b,0x61));
 assert(a.devices.ioapic.io.pins[5].remote_irr&&!b.devices.ioapic.io.pins[5].asserted);
 assert(persistent_irq(&b,true)&&pending(&b,0x61)&&!pending(&a,0x61));
 assert(persistent_irq(&a,false));
 assert(!a.devices.legacy.master.level5&&b.devices.legacy.master.level5);
 assert(!a.devices.ioapic.io.pins[5].asserted&&b.devices.ioapic.io.pins[5].asserted);
 /* A failed destination retains this VM's IOAPIC line and does not drive
  * its PIC or disturb another VM's completion route. */
 prepare(&a,0x51);a.devices.ioapic.destination[5]=2;
 assert(!persistent_irq(&a,true));
 assert(a.devices.ioapic.io.pins[5].asserted&&!a.devices.ioapic.io.pins[5].remote_irr);
 assert(!a.devices.legacy.master.level5&&b.devices.legacy.master.level5&&pending(&b,0x61));
 assert(a.devices.ioapic.io.context==&a&&b.devices.ioapic.io.context==&b);
 puts("disk IRQ: actual VM-local PIC/IOAPIC/LAPIC route, deassertion and failed destination isolation PASS");
}
