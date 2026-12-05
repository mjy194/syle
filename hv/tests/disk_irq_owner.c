#include "../../hvpp/boot/persistent_runtime.h"
#include "../../hvpp/boot/guest_irq_runtime.h"
#include "../core/firmware_vm.h"
#include <assert.h>
#include <stdio.h>
static struct vm_device_state a_devices,b_devices;
static struct firmware_vm a={.devices={.state=&a_devices}},b={.devices={.state=&b_devices}};
static struct guest_apic *test_apic(void *context,unsigned id){
 struct firmware_vm *vm=context;return id?0:&vm->bsp.lapic;
}
static bool win_io_enqueue(void *context,uint8_t vector){
 struct firmware_vm *vm=context;
 return syle_girq_ioapic_enqueue(&vm->devices.state->ioapic,vector,1,false,vm,test_apic,0);
}
static bool firmware_irq_line(struct firmware_vm *vm,unsigned pin,bool level){
 return ioapic_set_irq(&vm->devices.state->ioapic.io,pin,level);
}
static bool persistent_ioapic_irq5(void *ctx,bool level){return firmware_irq_line(ctx,5,level);}
static bool persistent_irq(struct firmware_vm *vm,bool level){
 return syle_persistent_irq(vm->devices.state->legacy_ready,&vm->devices.state->legacy.master,level,vm,
                            persistent_ioapic_irq5,pm04_level5);
}
static void prepare(struct firmware_vm *vm,unsigned vector){
 guest_apic_init(&vm->bsp.lapic,0);
 assert(lapic_write(&vm->bsp.lapic.irq,0x80f,0x1ff));
 ioapic_init_guest(&vm->devices.state->ioapic.io,win_io_enqueue,vm);
 vm->devices.state->ioapic.io.pins[5].low=0x8000|vector;
 assert(pm04_init_sources(&vm->devices.state->legacy.master,(uintptr_t)vm,0,false,57));
 vm->devices.state->legacy_ready=true;
}
static bool pending(struct firmware_vm *vm,unsigned vector){
 return (vm->bsp.lapic.irq.irr[vector/32]&(1u<<(vector%32)))!=0;
}
int main(void){
 prepare(&a,0x51);prepare(&b,0x61);
 assert(persistent_irq(&a,true));
 assert(a.devices.state->legacy.master.level5&&!b.devices.state->legacy.master.level5);
 assert(pending(&a,0x51)&&!pending(&b,0x51)&&!pending(&b,0x61));
 assert(a.devices.state->ioapic.io.pins[5].remote_irr&&!b.devices.state->ioapic.io.pins[5].asserted);
 assert(persistent_irq(&b,true)&&pending(&b,0x61)&&!pending(&a,0x61));
 assert(persistent_irq(&a,false));
 assert(!a.devices.state->legacy.master.level5&&b.devices.state->legacy.master.level5);
 assert(!a.devices.state->ioapic.io.pins[5].asserted&&b.devices.state->ioapic.io.pins[5].asserted);
 /* A failed destination retains this VM's IOAPIC line and does not drive
  * its PIC or disturb another VM's completion route. */
 prepare(&a,0x51);a.devices.state->ioapic.destination[5]=2;
 assert(!persistent_irq(&a,true));
 assert(a.devices.state->ioapic.io.pins[5].asserted&&!a.devices.state->ioapic.io.pins[5].remote_irr);
 assert(!a.devices.state->legacy.master.level5&&b.devices.state->legacy.master.level5&&pending(&b,0x61));
 assert(a.devices.state->ioapic.io.context==&a&&b.devices.state->ioapic.io.context==&b);
 puts("disk IRQ: actual VM-local PIC/IOAPIC/LAPIC route, deassertion and failed destination isolation PASS");
}
