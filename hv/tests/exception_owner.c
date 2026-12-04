#include "../core/firmware_vm.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct vm_device_state a_devices,b_devices;
static struct firmware_vm a={.devices={.state=&a_devices}},b={.devices={.state=&b_devices}};
static unsigned reads,writes,fail;
static uint32_t bad_field;
static uint64_t entry_info=0x80000b0d,entry_error;
static bool identity=true;
static bool irq_identity(void){return identity;}
static bool rd(uint32_t field,uint64_t *value){
 reads++;*value=field==0x4016?entry_info:field==0x4018?entry_error:0;return field!=bad_field;
}
static bool clear(void *ctx,uint32_t field,uint64_t value){
 (void)ctx;const uint32_t fields[]={0x4016,0x4018,0x401a};
 assert(writes<3&&field==fields[writes]&&!value);return ++writes!=fail;
}
#ifdef SYLE_WINDOWS_GUEST
#define pic_write clear
#else
#define irq_write clear
/* Policy is covered separately; this test checks adapter object selection. */
static bool fbg_after(struct vcpu_gp_event *event,uint32_t reason,uint32_t vector,uint32_t interruption,void *ctx,bool(*write)(void*,uint32_t,uint64_t)){
 assert(reason==30);return vcpu_gp_complete(event,true,vector,interruption,ctx,write);
}
#endif
static bool firmware_exception_read(void *ctx,uint32_t field,uint64_t *value){(void)ctx;return rd(field,value);}
#include "../../hvpp/boot/exception_handler.h"
static bool firmware_exception_pending(const struct firmware_vm *vm){
#ifdef SYLE_DEBUG_L1_PF
 return syle_exception_pending(&vm->bsp.gp,&vm->bsp.debug_pf);
#else
 return syle_exception_pending(&vm->bsp.gp,NULL);
#endif
}
#ifdef SYLE_WINDOWS_GUEST
static uint64_t firmware_exception_info(const struct firmware_vm *vm){
#ifdef SYLE_DEBUG_L1_PF
 return syle_exception_info(&vm->bsp.debug_pf);
#else
 (void)vm;
 return syle_exception_info(NULL);
#endif
}
#endif
static bool firmware_exception_entry(struct firmware_vm *vm){
 struct syle_exception_entry_state st={
  .gp=&vm->bsp.gp,
#ifdef SYLE_DEBUG_L1_PF
  .debug_pf=&vm->bsp.debug_pf,
#else
  .debug_pf=NULL,
#endif
  .irq_identity_ok=irq_identity(),
  .pic_inflight=vm->bsp.legacy_pic.runtime.inflight,
  .pic_event_active=vm->bsp.legacy_pic.runtime.irq.event.phase!=LEI_IDLE,
  .pic_reserved_serial=vm->devices.state->legacy.master.reserved.serial!=0,
  .pic_window=vm->bsp.legacy_pic.window,
  .irq_window_armed=vm->bsp.irq_window.armed,
 };
 return syle_exception_entry(&st,0,firmware_exception_read);
}
static bool firmware_exception_after(struct firmware_vm *vm,bool proven,uint32_t reason,uint32_t vector,uint32_t interruption){
#ifdef SYLE_WINDOWS_GUEST
 (void)reason;
#ifdef SYLE_DEBUG_L1_PF
 return syle_exception_after(&vm->bsp.gp,&vm->bsp.debug_pf,proven,vector,interruption,0,pic_write);
#else
 return syle_exception_after(&vm->bsp.gp,NULL,proven,vector,interruption,0,pic_write);
#endif
#else
 return proven&&irq_identity()&&fbg_after(&vm->bsp.gp,reason,vector,interruption,0,irq_write);
#endif
}
static void reset(void){
 /* Reset the static fixtures in place: the Windows VM is too large for stack temporaries. */
 memset(&a,0,sizeof a);
 memset(&b,0,sizeof b);
 memset(&a_devices,0,sizeof a_devices);
 memset(&b_devices,0,sizeof b_devices);
 a.devices.state=&a_devices;
 b.devices.state=&b_devices;
 reads=writes=fail=bad_field=0;identity=true;
 b.bsp.gp.pending=true;entry_info=0x80000b0d;entry_error=0;
}
int main(void){
 reset();assert(!firmware_exception_pending(&a)&&firmware_exception_pending(&b));
 assert(firmware_exception_entry(&a)&&!reads);
 assert(firmware_exception_entry(&b)&&reads==5);
 for(unsigned condition=0;condition<6;condition++){
  reset();
  switch(condition){
   case 0:b.bsp.gp.failed=true;break;
   case 1:b.bsp.legacy_pic.runtime.inflight=true;break;
   case 2:b.bsp.legacy_pic.window=true;break;
   case 3:b.bsp.irq_window.armed=true;break;
   case 4:b.devices.state->legacy.master.reserved.serial=1;break;
   case 5:identity=false;break;
  }
  assert(!firmware_exception_entry(&b)&&!reads);
  assert(firmware_exception_entry(&a));
 }
 const uint32_t fields[]={0x4016,0x4018,0x401a,0x4826,0x4824};
 for(unsigned i=0;i<5;i++){reset();bad_field=fields[i];assert(!firmware_exception_entry(&b));}
 for(unsigned at=0;at<=3;at++){
  reset();fail=at;
  assert(firmware_exception_after(&b,true,30,0,0)==(at==0));
  assert(writes==(at?at:3)&&b.bsp.gp.pending==(at!=0));
  assert(!a.bsp.gp.pending&&!a.bsp.gp.failed);
 }
 reset();assert(!firmware_exception_after(&b,false,30,0,0)&&!writes&&b.bsp.gp.pending);
 reset();assert(!firmware_exception_after(&b,true,30,0x80000000,0)&&!writes&&b.bsp.gp.pending);
#ifdef SYLE_WINDOWS_GUEST
 reset();assert(firmware_exception_info(&b)==0x80000b0d);
#endif
#ifdef SYLE_DEBUG_L1_PF
 reset();b.bsp.gp.pending=false;b.bsp.debug_pf.pending=true;b.bsp.debug_pf.error=5;
 entry_info=0x80000b0e;entry_error=5;
 assert(firmware_exception_pending(&b)&&!firmware_exception_pending(&a));
 assert(firmware_exception_info(&b)==0x80000b0e&&firmware_exception_info(&a)==0x80000b0d);
 assert(firmware_exception_entry(&b)&&reads==3);
 entry_error=4;assert(!firmware_exception_entry(&b));entry_error=5;
 assert(!firmware_exception_after(&b,false,30,0,0)&&!writes&&b.bsp.debug_pf.pending);
 assert(firmware_exception_after(&b,true,30,0,0)&&writes==2&&!b.bsp.debug_pf.pending);
 assert(b.bsp.debug_pf.error==5&&!a.bsp.debug_pf.pending&&!a.bsp.debug_pf.error);
 for(unsigned conflict=0;conflict<3;conflict++){
  reset();b.bsp.gp.pending=false;b.bsp.debug_pf.pending=true;b.bsp.debug_pf.error=5;
  entry_info=0x80000b0e;entry_error=5;
  if(conflict==0)b.bsp.gp.pending=true;else if(conflict==1)b.bsp.gp.failed=true;else b.bsp.gp.busy=true;
  assert(!firmware_exception_entry(&b)&&b.bsp.debug_pf.pending);
 }
 for(unsigned at=1;at<=2;at++){
  reset();b.bsp.debug_pf.pending=true;fail=at;
  assert(!firmware_exception_after(&b,true,30,0,0));
  assert(b.bsp.debug_pf.pending&&b.bsp.debug_pf.failed&&writes==at);
  assert(!firmware_exception_entry(&b)&&!reads);
  assert(!firmware_exception_after(&b,true,30,0,0)&&writes==at);
 }
#endif
 puts("exception adapters: VM ownership, entry event conflicts/read failures, completion proof and partial clearing PASS");
}
