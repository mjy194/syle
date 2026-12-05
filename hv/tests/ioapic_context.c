#include "../../hvpp/vm/guest_irq_runtime.h"
#include "../../hvpp/vm/devices/ioapic_state.h"
#include "../../hvpp/vm/vcpu/guest_apic.h"
#include <assert.h>
#include <stdio.h>
struct test_device_state {struct routed_ioapic_state ioapic;};
struct test_backing {struct test_device_state *state;};
struct firmware_vm {
 unsigned vcpu_count;
 struct test_device_state owned;
 struct test_backing back;
 struct test_backing *devices;
 struct {struct guest_apic lapic;} bsp;
 struct {struct {struct guest_apic lapic;} execution;} aps[1];
};
static struct guest_apic *test_apic(void *context,unsigned id){
 struct firmware_vm *vm=context;
 return id?&vm->aps[id-1].execution.lapic:&vm->bsp.lapic;
}
static bool win_io_enqueue(void *context,uint8_t vector){
 struct firmware_vm *vm=context;
 return syle_girq_ioapic_enqueue(&vm->devices->state->ioapic,vector,vm->vcpu_count,true,vm,test_apic,0);
}
static void init(struct firmware_vm *vm){
 *vm=(struct firmware_vm){.vcpu_count=2};vm->devices=&vm->back;vm->devices->state=&vm->owned;
 guest_apic_init(&vm->bsp.lapic,0);vm->bsp.lapic.irq.svr=0x1ff;
 guest_apic_init(&vm->aps[0].execution.lapic,0);vm->aps[0].execution.lapic.irq.svr=0x1ff;
 ioapic_init_guest(&vm->devices->state->ioapic.io,win_io_enqueue,vm);
 vm->devices->state->ioapic.io.pins[5].low=0x8051;
}
static bool pending(struct guest_apic *a){uint8_t vector=0;return guest_apic_select(a,&vector)&&vector==0x51;}
int main(void){
 struct firmware_vm first,second;init(&first);init(&second);
 first.devices->state->ioapic.destination[5]=1;
 assert(ioapic_set_irq(&first.devices->state->ioapic.io,5,true));
 assert(pending(&first.aps[0].execution.lapic)&&!pending(&first.bsp.lapic));
 assert(!pending(&second.aps[0].execution.lapic)&&!pending(&second.bsp.lapic));
 assert(ioapic_set_irq(&second.devices->state->ioapic.io,5,true)&&pending(&second.bsp.lapic));
 init(&first);first.devices->state->ioapic.destination[5]=255;
 assert(ioapic_set_irq(&first.devices->state->ioapic.io,5,true));
 assert(pending(&first.bsp.lapic)&&pending(&first.aps[0].execution.lapic));
 init(&first);first.devices->state->ioapic.destination[5]=255;first.devices->state->ioapic.delivery[5]=0x100;
 first.bsp.lapic.irq.tpr=0x20;
 assert(ioapic_set_irq(&first.devices->state->ioapic.io,5,true));
 assert(!pending(&first.bsp.lapic)&&pending(&first.aps[0].execution.lapic));
 init(&first);first.devices->state->ioapic.destination[5]=2;first.devices->state->ioapic.delivery[5]=0x800;
 first.bsp.lapic.dfr=first.aps[0].execution.lapic.dfr=UINT32_MAX;
 first.bsp.lapic.ldr=1u<<24;first.aps[0].execution.lapic.ldr=2u<<24;
 assert(ioapic_set_irq(&first.devices->state->ioapic.io,5,true));
 assert(!pending(&first.bsp.lapic)&&pending(&first.aps[0].execution.lapic));
 init(&first);first.bsp.lapic.irq.svr=0xff;
 assert(!ioapic_set_irq(&first.devices->state->ioapic.io,5,true));
 assert(!first.devices->state->ioapic.io.pins[5].remote_irr);
 /* A runtime-SMP domain with one vCPU retains the SMP no-target contract. */
 init(&first);first.vcpu_count=1;first.devices->state->ioapic.destination[5]=1;
 assert(ioapic_set_irq(&first.devices->state->ioapic.io,5,true)&&!pending(&first.bsp.lapic));
 assert(!syle_girq_ioapic_enqueue(&first.devices->state->ioapic,0x51,1,false,&first,test_apic,0));
 puts("IOAPIC context: distinct VMs, physical/logical targets, broadcast, lowest priority and failed enqueue PASS");
}
