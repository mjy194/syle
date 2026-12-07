#include "../../hvpp/vm/persistent_runtime.h"
#include "../../hvpp/vm/guest_irq_runtime.h"
#include "firmware_vm_fixture.h"
#include <assert.h>
#include <stdio.h>
static struct vm_device_state a_devices,b_devices;
VM_TEST_FIXTURE(a,&a_devices); VM_TEST_FIXTURE(b,&b_devices);
static struct guest_apic *test_apic(void *context,unsigned id){
 struct firmware_vm *vm=context;return id?0:&vm->bsp.lapic;
}
static bool win_io_enqueue(void *context,uint8_t vector){
 struct firmware_vm *vm=context;
 return syle_girq_ioapic_enqueue(&vm->devices->state->ioapic,vector,1,false,vm,test_apic,0);
}
static bool firmware_irq_line(struct firmware_vm *vm,unsigned pin,bool level){
 return ioapic_set_irq(&vm->devices->state->ioapic.io,pin,level);
}
static bool persistent_ioapic_irq5(void *ctx,bool level){return firmware_irq_line(ctx,5,level);}
static bool persistent_irq(struct firmware_vm *vm,bool level){
 return syle_persistent_irq(vm->devices->state->legacy_ready,&vm->devices->state->legacy.master,level,vm,
                            persistent_ioapic_irq5,pm04_level5);
}
static void prepare(struct firmware_vm *vm,unsigned vector){
 guest_apic_init(&vm->bsp.lapic,0);
 assert(lapic_write(&vm->bsp.lapic.irq,0x80f,0x1ff));
 ioapic_init_guest(&vm->devices->state->ioapic.io,win_io_enqueue,vm);
 vm->devices->state->ioapic.io.pins[5].low=0x8000|vector;
 assert(pm04_init_sources(&vm->devices->state->legacy.master,(uintptr_t)vm,0,false,57));
 vm->devices->state->legacy_ready=true;
}
static bool pending(struct firmware_vm *vm,unsigned vector){
 return (vm->bsp.lapic.irq.irr[vector/32]&(1u<<(vector%32)))!=0;
}
static bool g_ho_active,g_ho_rtc,g_ho_pause;
static uint64_t g_ho_bmp;
static unsigned g_ho_steps;
static bool ho_prep(void *c){(void)c;g_ho_steps|=1u;return true;}
static bool ho_rd(uint32_t f,uint64_t *v){if(f!=0x4004u)return false;*v=g_ho_bmp;return true;}
static bool ho_wr(void *c,uint32_t f,uint64_t v){(void)c;if(f!=0x4004u)return false;g_ho_bmp=v;g_ho_steps|=2u;return true;}
static bool ho_tpr(void *c){(void)c;g_ho_steps|=4u;return true;}
static bool ho_lists(void *c){(void)c;g_ho_steps|=8u;return true;}
static bool ho_msrbmp(void *c){(void)c;g_ho_steps|=16u;return true;}
static bool ho_pause(void *c){(void)c;g_ho_steps|=32u;return true;}
static bool ho_paging(void *c){(void)c;g_ho_steps|=64u;return true;}
static void test_girq_handoff_and_watch(void){
 struct syle_girq_handoff_ops base={
  .active=&g_ho_active,.rtc_calendar_writable=&g_ho_rtc,.native_pause=&g_ho_pause,
  .host_parallel=true,.msr_bitmap_enabled=true,.host_pause_exit_cap=false,
  .prepare_lapic=ho_prep,.rd=ho_rd,.irq_wr=ho_wr,.bind_tpr=ho_tpr,
  .bind_msr_lists=ho_lists,.enable_msr_bitmap=ho_msrbmp,.allow_native_pause=ho_pause,.enable_paging=ho_paging,
 };
 /* Fail-closed preflight for all 4 host-parallel requirements: zero callbacks, RTC & bitmap untouched. */
 for(unsigned miss=0;miss<4u;miss++){
  struct syle_girq_handoff_ops bad=base;
  if(miss==0u)bad.bind_msr_lists=0;
  else if(miss==1u)bad.enable_msr_bitmap=0;
  else if(miss==2u)bad.allow_native_pause=0;
  else bad.native_pause=0;
  g_ho_active=false;g_ho_rtc=false;g_ho_pause=false;g_ho_bmp=0x3u;g_ho_steps=0;
  assert(!syle_girq_handoff(&bad)&&!g_ho_active&&!g_ho_rtc&&!g_ho_pause&&g_ho_bmp==0x3u&&g_ho_steps==0);
 }
 /* Non-parallel config allows all host-parallel callbacks/outputs to be NULL. */
 {
  struct syle_girq_handoff_ops np=base;
  np.host_parallel=false;np.bind_msr_lists=0;np.enable_msr_bitmap=0;np.allow_native_pause=0;np.native_pause=0;
  g_ho_active=false;g_ho_rtc=false;g_ho_pause=false;g_ho_bmp=0x3u;g_ho_steps=0;
  assert(syle_girq_handoff(&np)&&g_ho_active&&g_ho_rtc&&!g_ho_pause&&g_ho_bmp==1u&&g_ho_steps==(1u|2u|4u|64u));
 }
 /* Parallel config with msr_bitmap_enabled=false and host_pause_exit_cap=true skips optional callbacks. */
 {
  struct syle_girq_handoff_ops pc=base;
  pc.msr_bitmap_enabled=false;pc.host_pause_exit_cap=true;
  pc.enable_msr_bitmap=0;pc.allow_native_pause=0;pc.native_pause=0;
  g_ho_active=false;g_ho_rtc=false;g_ho_pause=false;g_ho_bmp=0x3u;g_ho_steps=0;
  assert(syle_girq_handoff(&pc)&&g_ho_active&&g_ho_rtc&&!g_ho_pause&&g_ho_bmp==1u&&g_ho_steps==(1u|2u|4u|8u|64u));
 }
 /* Full host-parallel handoff + active=true early no-op + runtime callback failure. */
 g_ho_active=false;g_ho_rtc=false;g_ho_pause=false;g_ho_bmp=0x3u;g_ho_steps=0;
 assert(syle_girq_handoff(&base)&&g_ho_active&&g_ho_rtc&&g_ho_pause&&g_ho_bmp==1u&&g_ho_steps==127u);
 {
  struct syle_girq_handoff_ops already={.active=&g_ho_active};
  g_ho_steps=0;
  assert(syle_girq_handoff(&already)&&g_ho_steps==0);
 }
 g_ho_active=false;g_ho_bmp=0u;
 assert(!syle_girq_handoff(&base)&&!g_ho_active);
}
int main(void){
 prepare(&a,0x51);prepare(&b,0x61);
 assert(persistent_irq(&a,true));
 assert(a.devices->state->legacy.master.level5&&!b.devices->state->legacy.master.level5);
 assert(pending(&a,0x51)&&!pending(&b,0x51)&&!pending(&b,0x61));
 assert(a.devices->state->ioapic.io.pins[5].remote_irr&&!b.devices->state->ioapic.io.pins[5].asserted);
 assert(persistent_irq(&b,true)&&pending(&b,0x61)&&!pending(&a,0x61));
 assert(persistent_irq(&a,false));
 assert(!a.devices->state->legacy.master.level5&&b.devices->state->legacy.master.level5);
 assert(!a.devices->state->ioapic.io.pins[5].asserted&&b.devices->state->ioapic.io.pins[5].asserted);
 /* A failed destination retains this VM's IOAPIC line and does not drive
  * its PIC or disturb another VM's completion route. */
 prepare(&a,0x51);a.devices->state->ioapic.destination[5]=2;
 assert(!persistent_irq(&a,true));
 assert(a.devices->state->ioapic.io.pins[5].asserted&&!a.devices->state->ioapic.io.pins[5].remote_irr);
 assert(!a.devices->state->legacy.master.level5&&b.devices->state->legacy.master.level5&&pending(&b,0x61));
 assert(a.devices->state->ioapic.io.context==&a&&b.devices->state->ioapic.io.context==&b);
 test_girq_handoff_and_watch();
 puts("disk IRQ: actual VM-local PIC/IOAPIC/LAPIC route, deassertion and failed destination isolation PASS");
}
