#include "../../hvpp/vm/devices/pio_adapters.h"
#include "firmware_vm_fixture.h"
#include <assert.h>
#include <stdio.h>
static struct vm_device_state a_devices,b_devices;
VM_TEST_FIXTURE(a,&a_devices); VM_TEST_FIXTURE(b,&b_devices);
static unsigned writes;
static bool fail_write;
static bool pic_write(void *context,uint32_t field,uint64_t value){
 (void)context;assert(field==0x681e&&value==0x1001);writes++;return !fail_write;
}
#include "vm/legacy_disk_runtime.h"
#include "vm/devices/legacy_runtime.h"
static bool access(struct firmware_vm *vm,uint8_t value){
 uint64_t g[15]={value};g[3]=0x61;
 return syle_legacy_pit2_io(&vm->devices->state->pit2,&vm->devices->state->pit2_ready,
  vm->bsp.firmware_apic.reference,vm->bsp.firmware_apic.clock.timer.origin,g,0x1000,UINT64_C(0x61)<<16,1,pic_write);
}
int main(void){
 a.bsp.firmware_apic.reference=10000000;b.bsp.firmware_apic.reference=20000000;
 assert(access(&a,1)&&access(&b,2));
 assert(a.devices->state->pit2_ready&&b.devices->state->pit2_ready);
 assert(a.devices->state->pit2.ticks==LPIT_HZ&&b.devices->state->pit2.ticks==2*LPIT_HZ);
 assert(a.devices->state->pit2.gate&&!a.devices->state->pit2.speaker);
 assert(!b.devices->state->pit2.gate&&b.devices->state->pit2.speaker);
 fail_write=true;assert(!access(&a,0)&&a.devices->state->pit2.failed&&a.devices->state->pit2.gate);
 fail_write=false;assert(access(&b,3)&&!b.devices->state->pit2.failed&&b.devices->state->pit2.gate);
 unsigned before=writes;assert(!access(&a,0)&&writes==before);
 a.devices->state->pit2=(struct lpit2){0};a.devices->state->pit2_ready=false;
 assert(access(&a,0)&&!a.devices->state->pit2.failed&&b.devices->state->pit2.speaker);
 b.bsp.firmware_apic.reference=0;b.bsp.firmware_apic.clock.timer.origin=1;
 before=writes;assert(!access(&b,0)&&writes==before&&b.devices->state->pit2.gate);
 puts("PIT2 adapter: VM-local time/device/init/failure, peer isolation and restart PASS");
}
