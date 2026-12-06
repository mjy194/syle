#include "../../hvpp/vm/devices/disk_exit_adapter.h"
#include "firmware_vm_fixture.h"
#include "../arch/x86/vmx/io_instruction.h"
#include <assert.h>
#include <stdio.h>
static struct vm_device_state a_devices,b_devices;
VM_TEST_FIXTURE(a,&a_devices); VM_TEST_FIXTURE(b,&b_devices);
static bool input,fail_write;
static unsigned writes,reads,transports,irq_calls;
static unsigned reenter_at,reenter_write;
static uint64_t flags=2,blocking,pending_debug,dr7=0x400,event,vector;
static uint32_t read_failure,write_failure;
static bool trace_writes;
static uint32_t write_fields[3];
static bool rd(uint32_t field,uint64_t *value){
 if(field==read_failure)return false;
 switch(field){
 case 0x6820:*value=flags;break;
 case 0x4824:*value=blocking;break;
 case 0x6822:*value=pending_debug;break;
 case 0x681a:*value=dr7;break;
 case 0x4016:*value=event;break;
 case 0x4408:*value=vector;break;
 default:assert(0);
 }
 return true;
}
static bool access(struct firmware_vm *,unsigned,bool,bool,uint64_t *);
static void reenter(unsigned stage){
 if(reenter_at!=stage)return;
 reenter_at=0;uint64_t value=0;
 assert(!access(&a,0xcfc,true,true,&value));
}
static struct firmware_vm *irq_vm,*drained;
static struct vfr *aborted;
static struct firmware_vm *fetch_vm;
static size_t vm_instruction_fetch(struct firmware_vm *vm,uint64_t rip,uint8_t *bytes){fetch_vm=vm;assert(rip==0x1000);bytes[0]=input?0xed:0xef;return 1;}
static bool observation_ok(void){return true;}
static bool pic_write(void *ctx,uint32_t field,uint64_t value){
 (void)ctx;
 if(trace_writes){assert(writes<3);write_fields[writes]=field;}
 if(field==0x6820)assert(value==(flags&~UINT64_C(0x10000)));
 else if(field==0x4824)assert(value==(blocking&~UINT64_C(3)));
 else assert(field==0x681e&&value==0x1001);
 writes++;if(!reenter_write||reenter_write==writes)reenter(4);
 return !fail_write&&field!=write_failure;
}
static bool persistent_irq(struct firmware_vm *vm,bool level){(void)level;irq_vm=vm;irq_calls++;reenter(5);return true;}
static bool persistent_drain(struct firmware_vm *vm){drained=vm;reenter(1);return true;}
static uint64_t fmp_tsc(void){return 0;}
void vfr_abort(struct vfr *ram){aborted=ram;ram->active=false;}
static bool disk_transport_config(firmware_disk_device *disk,unsigned off,unsigned width,bool write,uint32_t *value){transports++;reenter(3);return vrwt_config(disk,off,width,write,value);}
static bool disk_transport_io(firmware_disk_device *disk,uint16_t port,unsigned width,bool write,uint32_t *value){transports++;reenter(3);return vrwt_io(disk,port,width,write,value);}
static bool read_ram(void *ctx,uint64_t address,void *out,size_t size){
 (void)ctx;(void)address;assert(size==2);reads++;((uint8_t*)out)[0]=((uint8_t*)out)[1]=0;reenter(2);return true;
}
#include "vm/legacy_disk_runtime.h"
static bool disk_port(const struct firmware_vm *vm,uint16_t p){
 return syle_disk_port(vm,p,true);
}
static bool disk_read_field(void*x,uint32_t field,uint64_t*out){(void)x;return rd(field,out);}
static bool disk_config_cb(void *disk,unsigned off,unsigned width,bool write,uint32_t *value){
 return disk_transport_config(disk,off,width,write,value);
}
static bool disk_pio_cb(void *disk,uint16_t port,unsigned width,bool write,uint32_t *value){
 return disk_transport_io(disk,port,width,write,value);
}
static bool disk_cpu_io(struct firmware_vm *vm,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len,bool config){
 const struct syle_disk_exit_ops ops={
  .writable=true,
  .fetch=vm_instruction_fetch,.observe=observation_ok,.read=disk_read_field,.write=pic_write,
#ifdef SYLE_FIRMWARE_PERSISTENT
  .irq=persistent_irq,
#endif
#ifdef SYLE_BOOT_PERF
  .perf=true,.drain=persistent_drain,.clock=fmp_tsc,
#endif
  .config=disk_config_cb,.pio=disk_pio_cb,
 };
 return syle_disk_cpu_io(vm,g,rip,q,len,config,&ops);
}
static bool access(struct firmware_vm *vm,unsigned port,bool read,bool config,uint64_t *value){
 uint64_t g[15]={*value};g[3]=port;input=read;
 bool ok=disk_cpu_io(vm,g,0x1000,((uint64_t)port<<16)|3|(read?8:0),1,config);
 if(ok)assert(fetch_vm==vm);
 *value=g[0];return ok;
}
int main(void){
 firmware_vm_bind_devices(&a,&a_devices);firmware_vm_bind_devices(&b,&b_devices);
 a_devices.disk_attached=b_devices.disk_attached=true;
 a.devices->disk->bar=0xc000;b.devices->disk->bar=0xd000;
 a.devices->disk->command=b.devices->disk->command=1;
 a.devices->state->console.bar=0xc080;b.devices->state->console.bar=0xd080;
 a.devices->state->pci.pci.address=b.devices->state->pci.pci.address=16;
 assert(disk_port(&a,0xc010)&&!disk_port(&b,0xc010));
 assert(disk_port(&b,0xd010)&&!disk_port(&a,0xd010));
 a_devices.disk_attached=false;
 assert(!disk_port(&a,0xc010)&&disk_port(&b,0xd010));
 a_devices.disk_attached=true;
 uint64_t value=0xc081;unsigned before=writes;
 assert(!access(&a,0xcfc,false,true,&value)&&writes==before);
 assert(access(&b,0xcfc,false,true,&value)&&b.devices->disk->bar==0xc080&&irq_vm==&b);
 assert(a.devices->disk->bar==0xc000&&!a.devices->disk->failed);
 a.devices->state->pci.pci.address=0;value=0;
 assert(access(&a,0xcfc,true,true,&value)&&value==0x10011af4&&irq_vm==&a);
 value=0;assert(access(&b,0xcfc,true,true,&value)&&value==0xc081&&irq_vm==&b);
 a.devices->disk->deferred=true;value=0;
 assert(access(&a,0xc008,false,false,&value)&&drained==&a);
 assert(b.devices->disk->bar==0xc080);
 fail_write=true;value=0xc101;
 assert(!access(&b,0xcfc,false,true,&value));
 assert(b.devices->disk->failed&&b.devices->disk->backend.failed&&aborted==&b.devices->disk_ram);
 assert(b.devices->disk->bar==0xc080&&!a.devices->disk->failed);
 fail_write=false;value=0;
 assert(access(&a,0xcfc,true,true,&value)&&value==0x10011af4);
 /* Reentry from each callback cannot publish over the poisoned guard,
  * continue to later effects, or replay the original access. */
 for(unsigned stage=1;stage<=5;stage++){
  vm_test_reset(&a,&a_devices);a_devices=(struct vm_device_state){0};firmware_vm_bind_devices(&a,&a_devices);a.devices->disk->bar=0xc000;a.devices->disk->command=1;
  a.devices->state->console.bar=0xd000;a.devices->state->pci.pci.address=16;
  a.devices->disk->io.read=read_ram;a.devices->disk->deferred=stage==1;
  reenter_at=stage;writes=reads=transports=irq_calls=0;aborted=0;
  value=stage==1?0:stage==2?1:stage==5?0xdeadbeef:0xc041;
  uint64_t original=value;
  assert(!access(&a,stage<=2?0xc008:0xcfc,stage==5,stage>=3,&value));
  assert(a.devices->state->disk_access.failed&&!a.devices->state->disk_access.busy&&value==original);
  assert(reads==(stage==2)&&transports==(stage>=3)&&writes==(stage>=4)&&irq_calls==(stage==5));
  if(stage<5)assert(a.devices->disk->bar==0xc000);
  if(stage==1)assert(!aborted); /* Draining may still own a host task. */
  if(stage==3||stage==4)assert(aborted==&a.devices->disk_ram);
  before=writes;unsigned old_transports=transports;
  assert(!access(&a,0xcfc,true,true,&value)&&writes==before&&transports==old_transports);
  assert(b.devices->disk->bar==0xc080&&b.devices->disk->failed);
 }
 trace_writes=true;flags=0x10202;blocking=9;
 const uint32_t order[]={0x6820,0x4824,0x681e};
 for(unsigned read=0;read<2;read++)for(unsigned failure=0;failure<=6;failure++){
  vm_test_reset(&a,&a_devices);a_devices=(struct vm_device_state){0};firmware_vm_bind_devices(&a,&a_devices);a.devices->disk->bar=0xc000;a.devices->disk->command=1;
  a.devices->state->console.bar=0xd000;a.devices->state->pci.pci.address=16;
  writes=transports=irq_calls=0;aborted=0;
  write_failure=failure&&failure<=3?order[failure-1]:0;
  reenter_at=failure>3?4:0;reenter_write=failure>3?failure-3:0;
  value=read?0xdeadbeef:0xc041;uint64_t original=value;
  assert(access(&a,0xcfc,read,true,&value)==!failure);
  unsigned count=failure?(failure<=3?failure:failure-3):3;
  assert(writes==count&&transports==1&&irq_calls==!failure);
  for(unsigned i=0;i<count;i++)assert(write_fields[i]==order[i]);
  assert(!a.devices->state->disk_access.busy);
  if(failure){
   assert(a.devices->state->disk_access.failed&&a.devices->disk->failed&&aborted==&a.devices->disk_ram);
   assert(a.devices->disk->bar==0xc000&&value==original);
   assert(!access(&a,0xcfc,read,true,&value)&&writes==count&&transports==1);
  }else assert(read?value==0xc001:a.devices->disk->bar==0xc040);
 }
 trace_writes=false;write_failure=reenter_at=reenter_write=0;flags=2;blocking=0;
 const uint32_t capture_fields[]={0x6820,0x4824,0x6822,0x681a,0x4016,0x4408};
 for(unsigned i=0;i<6;i++){
  vm_test_reset(&a,&a_devices);a_devices=(struct vm_device_state){0};firmware_vm_bind_devices(&a,&a_devices);a.devices->disk->bar=0xc000;a.devices->disk->command=1;a.devices->disk->deferred=true;
  writes=transports=0;drained=0;read_failure=capture_fields[i];value=0;
  assert(!access(&a,0xc008,false,false,&value)&&!writes&&!transports&&!drained);
 }
 read_failure=0;
 uint64_t *bad_fields[]={&flags,&blocking,&pending_debug,&dr7,&event,&vector};
 const uint64_t bad_values[]={0x102,3,1,0,1,0x80000000};
 for(unsigned i=0;i<6;i++){
  vm_test_reset(&a,&a_devices);a_devices=(struct vm_device_state){0};firmware_vm_bind_devices(&a,&a_devices);a.devices->disk->bar=0xc000;a.devices->disk->command=1;a.devices->disk->deferred=true;
  writes=transports=0;drained=0;uint64_t saved=*bad_fields[i];*bad_fields[i]=bad_values[i];value=0;
  assert(!access(&a,0xc008,false,false,&value)&&!writes&&!transports&&!drained);
  *bad_fields[i]=saved;
 }
 uint64_t g[15]={0};g[3]=0xc008;
 assert(!disk_cpu_io(&a,g,UINT64_MAX,UINT64_C(0xc008)<<16|3,1,false));
 puts("disk I/O: real transport, VM-local BAR decoding/collision, config selection, drain, IRQ and failed commit, RF/shadow retirement and pre-effect admission PASS");
}
