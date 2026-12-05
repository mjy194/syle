#include "../../hvpp/vm/devices/hpet.h"
#include "../arch/x86/vmx/retire.h"
#include "../guest_mmio_mov.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
struct fat_exit {uint64_t rflags,blocking;};
struct native {uint64_t gpr[15];};
struct nested_l1_context {struct native *l1_native;};
static struct test_device_state {struct hpet_device hpet;struct hpet_access_guard hpet_access;} device_state;
static struct {struct {struct test_device_state *state;} devices;} firmware_vm={.devices={.state=&device_state}};
static struct hpet_device before;
static struct native native;
static unsigned calls,fail_at,reenter_at;
static uint32_t fields[8];
static uint64_t values[8];
static bool unused_commit(void *context,uint64_t value){(void)context;(void)value;assert(0);return false;}
static bool capture_commit(void *context,uint64_t value){*(uint64_t *)context=value;return true;}
static bool wr(uint32_t field,uint64_t value){
 assert(!memcmp(&before,&firmware_vm.devices.state->hpet,sizeof before));
 for(unsigned i=0;i<15;i++)assert(native.gpr[i]==0xaaaa);
 assert(calls<8);fields[calls]=field;values[calls]=value;calls++;
 if(calls==reenter_at)
  assert(!hpet_access_commit(&firmware_vm.devices.state->hpet,&firmware_vm.devices.state->hpet_access,
      100,0xf0,4,true,999,0,unused_commit));
 return calls!=fail_at;
}
#include "../../hvpp/vm/vcpu/state.h"
static bool cpu_state_write(void *c,uint32_t field,uint64_t value){(void)c;return wr(field,value);}
#include "register.inc"
static bool nested_reentry_event(struct nested_l1_context *cpu){assert(cpu->l1_native==&native);return wr(0x4016,0);}
#include "../../hvpp/boot/hpet_runtime.h"
static bool hc_wr(void *c,uint32_t field,uint64_t value){(void)c;return wr(field,value);}
static bool firmware_hpet_commit_write(void *context,uint32_t field,uint64_t value){
 struct hpet_access_guard *guard=context;
 return guard&&!guard->failed&&guard->busy&&wr(field,value)&&!guard->failed&&guard->busy;
}
#include "nested.inc"
static void setup(void){
 hpet_init(&firmware_vm.devices.state->hpet,true);firmware_vm.devices.state->hpet.count=9;
 firmware_vm.devices.state->hpet_access=(struct hpet_access_guard){0};
 before=firmware_vm.devices.state->hpet;calls=fail_at=reenter_at=0;
 for(unsigned i=0;i<15;i++)native.gpr[i]=0xaaaa;
}
static bool run_on(struct hpet_device *device,struct hpet_access_guard *guard,
                   bool nested,bool write,unsigned reg,bool rf){
 struct guest_mmio_mov mov={.next_rip=0x1003,.width=4,.reg=reg,.write=write};
 struct fat_exit exit={.rflags=0x202|(rf?0x10000:0),.blocking=8};
 struct syle_hpet_native_commit normal={&mov,exit.rflags,exit.blocking,native.gpr,guard,NULL,hc_wr};
 struct nested_l1_context cpu={.l1_native=&native};
 struct nested_hpet_instruction l2={&cpu,&mov,exit.rflags,9,guard};
 return hpet_access_commit(device,guard,
     100,0xf0,4,write,123,nested?(void*)&l2:(void*)&normal,
     nested?nested_hpet_commit:syle_hpet_commit_native);
}
static bool run(bool nested,bool write,unsigned reg,bool rf){
 return run_on(&firmware_vm.devices.state->hpet,&firmware_vm.devices.state->hpet_access,nested,write,reg,rf);
}
int main(void){
 /* An invalid register must never reach architectural commit. Its failure
  * remains local to the owning VM; a separate device can still complete. */
 struct hpet_device a,b;
 struct hpet_access_guard ga={0},gb={0};
 hpet_init(&a,true);hpet_init(&b,true);
 uint64_t captured=0;
 assert(!hpet_access_commit(&a,&ga,100,0xffc,8,true,1,0,unused_commit));
 assert(ga.failed&&!ga.busy&&a.count==0);
 assert(hpet_access_commit(&b,&gb,100,0xf0,4,true,17,&captured,capture_commit));
 assert(b.count==17&&captured==17&&!gb.failed&&!gb.busy);
 assert(!hpet_access_commit(&a,&ga,100,0xf0,4,true,1,0,unused_commit));
 for(unsigned nested=0;nested<2;nested++)for(unsigned write=0;write<2;write++)
 for(unsigned rsp=0;rsp<2;rsp++)for(unsigned rf=0;rf<2;rf++){
  setup();assert(run(nested,write,rsp?4:0,rf));
  unsigned total=calls,index=0;
  if(!write&&rsp){assert(fields[index]==0x681c&&values[index]==9);index++;}
  if(rf){assert(fields[index]==0x6820&&values[index]==0x202);index++;}
  if(nested){assert(fields[index]==0x4824&&values[index]==8);index++;}
  assert(fields[index]==0x681e&&values[index]==0x1003);index++;
  if(nested){assert(fields[index]==0x4016);index++;}
  assert(index==total&&firmware_vm.devices.state->hpet.count==(write?123u:9u));
  assert(native.gpr[0]==(!write&&!rsp?9:0xaaaa));
  for(unsigned reentry=0;reentry<2;reentry++)for(unsigned fail=1;fail<=total;fail++){
   setup();if(reentry)reenter_at=fail;else fail_at=fail;
   assert(!run(nested,write,rsp?4:0,rf));
   assert(calls==fail&&firmware_vm.devices.state->hpet_access.failed&&!firmware_vm.devices.state->hpet_access.busy);
   assert(!memcmp(&before,&firmware_vm.devices.state->hpet,sizeof before));
   for(unsigned i=0;i<15;i++)assert(native.gpr[i]==0xaaaa);
   assert(!run(nested,write,rsp?4:0,rf)&&calls==fail);
  }
 }
 /* Production callbacks must use the supplied guard even when another VM's
  * guard is poisoned. Cover the RSP write as well as shared retirement. */
 for(unsigned nested=0;nested<2;nested++)for(unsigned rsp=0;rsp<2;rsp++){
  setup();firmware_vm.devices.state->hpet_access.failed=true;
  struct hpet_device other=firmware_vm.devices.state->hpet;
  struct hpet_access_guard guard={0};
  assert(run_on(&other,&guard,nested,false,rsp?4:0,true));
  assert(!guard.failed&&!guard.busy&&firmware_vm.devices.state->hpet_access.failed);
 }
 puts("HPET commit: production BSP/AP and nested writes, staged registers/device, failures and reentry PASS");
}
