#include "../../hvpp/vm/persistent_runtime.h"
#include "firmware_vm_fixture.h"
#include "../arch/x86/vmx/io_instruction.h"
#include "../arch/x86/vmx/retire.h"
#include <assert.h>
#include <stdio.h>
VM_TEST_FIXTURE(a,0); VM_TEST_FIXTURE(b,0);
static bool input,fail_write,fail_flush;
static unsigned flush_a,flush_b,writes;
static uint64_t guest_flags=2,guest_blocking,guest_pending,guest_dr7=0x400,guest_event,guest_vector,guest_cs;
static uint32_t read_failure,write_failure;
static uint32_t written_fields[3];
static unsigned retire_writes;
static bool trace_retirement;
static unsigned reenter_at,reenter_port,reenter_write;
static bool access(struct firmware_vm *,unsigned,bool,uint64_t *);
static void reenter(unsigned stage){
 if(reenter_at!=stage)return;
 uint64_t value=1;
 assert(!access(&a,reenter_port,false,&value));
}
static size_t io_instruction_fetch(uint64_t rip,uint8_t *bytes){
 assert(rip==0x1000);bytes[0]=input?0xec:0xee;return 1;
}
static bool rd(uint32_t field,uint64_t *value){
 if(field==read_failure)return false;
 switch(field){
 case 0x0802:*value=guest_cs;break;
 case 0x6820:*value=guest_flags;break;
 case 0x4824:*value=guest_blocking;break;
 case 0x6822:*value=guest_pending;break;
 case 0x681a:*value=guest_dr7;break;
 case 0x4016:*value=guest_event;break;
 case 0x4408:*value=guest_vector;break;
 default:assert(0);
 }
 return true;
}
static bool irq_write(void *context,uint32_t field,uint64_t value){
 (void)context;
 if(trace_retirement){assert(retire_writes<3);written_fields[retire_writes++]=field;}
 if(field==0x6820)assert(value==(guest_flags&~UINT64_C(0x10000)));
 else if(field==0x4824)assert(value==(guest_blocking&~UINT64_C(3)));
 else assert(field==0x681e&&value==0x1001);
 writes++;if(!reenter_write||retire_writes==reenter_write)reenter(2);return !fail_write&&field!=write_failure;
}
static bool flush(void *context){
 unsigned *count=context;(*count)++;reenter(1);return !fail_flush;
}
#ifdef SYLE_BOOT_PERF
static bool fail_drain;
static bool persistent_drain(struct firmware_vm *vm){assert(vm==&a||vm==&b);reenter(3);return !fail_drain;}
#endif
static size_t test_fetch(void *ctx,uint64_t rip,uint8_t bytes[15]){
 (void)ctx;return io_instruction_fetch(rip,bytes);
}
static bool test_read(void *ctx,uint32_t field,uint64_t *value){
 (void)ctx;return rd(field,value);
}
#ifdef SYLE_BOOT_PERF
static bool test_drain(void *ctx){return persistent_drain(ctx);}
#endif
static struct syle_persistent_platform_io test_io(struct firmware_vm *vm){
 return (struct syle_persistent_platform_io){.ctx=vm,.io_fetch=test_fetch,.vmread=test_read,.vmwrite=irq_write,
#ifdef SYLE_BOOT_PERF
 .drain=test_drain,
#endif
 };
}
static bool persistent_cpu_reset(struct firmware_vm *vm,uint64_t regs[15],uint64_t rip,uint64_t q,unsigned len){
 const struct syle_persistent_platform_io io=test_io(vm);
 return syle_persistent_cpu_reset(&vm->platform_control,&vm->devices->backing,regs,rip,q,len,&io);
}
static bool persistent_cpu_config_probe(struct firmware_vm *vm,uint64_t regs[15],uint64_t rip,uint64_t q,unsigned len){
 const struct syle_persistent_platform_io io=test_io(vm);
 return syle_persistent_cpu_config_probe(&vm->platform_control,&vm->devices->backing,regs,rip,q,len,&io);
}
static bool access(struct firmware_vm *vm,unsigned port,bool read,uint64_t *value){
 uint64_t g[15]={*value};g[3]=port;input=read;
 uint64_t q=((uint64_t)port<<16)|(read?8:0);
 bool ok=port==0xcfb?persistent_cpu_config_probe(vm,g,0x1000,q,1):
                       persistent_cpu_reset(vm,g,0x1000,q,1);
 *value=g[0];return ok;
}
int main(void){
 a.devices->backing.store.ctx=&flush_a;a.devices->backing.store.flush=flush;
 b.devices->backing.store.ctx=&flush_b;b.devices->backing.store.flush=flush;
 uint64_t value=1;assert(access(&a,0xcfb,false,&value));
 value=0xab00;assert(access(&a,0xcfb,true,&value)&&value==0xab01);
 value=0xab00;assert(access(&b,0xcfb,true,&value)&&value==0xab00);
 fail_write=true;value=1;assert(!access(&b,0xcfb,false,&value));
 assert(!b.platform_control.cfb&&b.platform_control.failed);fail_write=false;
 b.platform_control=(struct firmware_platform_control){0};
 value=2;assert(access(&a,0xcf9,false,&value));
 value=0;assert(access(&a,0xcf9,true,&value)&&value==2);
 assert(!a.platform_control.reboot&&!b.platform_control.cf9);
 value=6;assert(access(&a,0xcf9,false,&value));
 assert(a.platform_control.reboot&&flush_a==1&&flush_b==0);
 fail_flush=true;value=0xfe;assert(!access(&b,0x64,false,&value));
 assert(!b.platform_control.reboot&&flush_b==1);
 fail_flush=false;assert(!access(&b,0x64,false,&value)&&flush_b==1);
 b.platform_control=(struct firmware_platform_control){0};
 assert(access(&b,0x64,false,&value));
 assert(b.platform_control.reboot&&flush_b==2);
 a.platform_control=(struct firmware_platform_control){0};
 assert(!a.platform_control.reboot&&!a.platform_control.cf9&&!a.platform_control.cfb);
 assert(b.platform_control.reboot);
 /* A successful external flush followed by failed retirement must not
  * publish reset/latch state or flush again on retry. */
 a.platform_control.cf9=2;fail_write=true;value=6;
 unsigned before=flush_a;
 assert(!access(&a,0xcf9,false,&value));
 assert(a.platform_control.failed&&!a.platform_control.busy);
 assert(a.platform_control.cf9==2&&!a.platform_control.reboot&&flush_a==before+1);
 fail_write=false;assert(!access(&a,0xcf9,false,&value)&&flush_a==before+1);
 /* Reads retain the caller's RAX when VMCS retirement fails. */
 for(unsigned port=0;port<2;port++){
  a.platform_control=(struct firmware_platform_control){.cf9=2,.cfb=1};
  value=0xab00;fail_write=true;
  assert(!access(&a,port?0xcfb:0xcf9,true,&value)&&value==0xab00);
  assert(a.platform_control.failed&&!a.platform_control.busy);
 }
 fail_write=false;
 /* Both entry points reject reentry from either flush or RIP commit,
  * even when the outer callback reports success. */
 for(unsigned stage=1;stage<=2;stage++)for(unsigned inner=0;inner<2;inner++){
  a.platform_control=(struct firmware_platform_control){.cf9=2};
  reenter_at=stage;reenter_port=inner?0xcfb:0xcf9;
  value=6;unsigned old_writes=writes;before=flush_a;
  assert(!access(&a,0xcf9,false,&value));
  assert(a.platform_control.failed&&!a.platform_control.busy);
  assert(a.platform_control.cf9==2&&!a.platform_control.reboot);
  assert(writes==old_writes+(stage==2)&&flush_a==before+1);
  assert(!access(&a,0xcf9,false,&value)&&flush_a==before+1);
 }
 for(unsigned inner=0;inner<2;inner++){
  a.platform_control=(struct firmware_platform_control){0};
  reenter_at=2;reenter_port=inner?0xcfb:0xcf9;value=1;
  assert(!access(&a,0xcfb,false,&value));
  assert(a.platform_control.failed&&!a.platform_control.busy&&!a.platform_control.cfb);
 }
 reenter_at=0;
#ifdef SYLE_BOOT_PERF
 for(unsigned failure=0;failure<3;failure++){
  a.platform_control=(struct firmware_platform_control){.cf9=2};
  fail_drain=failure==0;reenter_at=failure?3:0;
  reenter_port=failure==1?0xcf9:0xcfb;
  unsigned old_writes=writes;before=flush_a;value=6;
  assert(!access(&a,0xcf9,false,&value));
  assert(a.platform_control.failed&&!a.platform_control.busy);
  assert(a.platform_control.cf9==2&&!a.platform_control.reboot);
  assert(writes==old_writes&&flush_a==before);
 }
 fail_drain=false;reenter_at=0;
#endif
 assert(b.platform_control.reboot&&!b.platform_control.failed);
 /* Both reset and CFB use shared RF/shadow/RIP retirement. */
 trace_retirement=true;guest_flags=0x10202;guest_blocking=9;
 const uint32_t order[]={0x6820,0x4824,0x681e};
 for(unsigned port=0;port<2;port++)for(unsigned failure=0;failure<=3;failure++){
  a.platform_control=(struct firmware_platform_control){0};retire_writes=0;
  write_failure=failure?order[failure-1]:0;value=port?1:6;
  assert(access(&a,port?0xcfb:0xcf9,false,&value)==!failure);
  assert(retire_writes==(failure?failure:3));
  for(unsigned i=0;i<retire_writes;i++)assert(written_fields[i]==order[i]);
  assert(!a.platform_control.busy);
  if(failure)assert(a.platform_control.failed&&!a.platform_control.cf9&&!a.platform_control.cfb&&!a.platform_control.reboot);
 }
 write_failure=0;reenter_at=2;reenter_port=0xcfb;
 for(unsigned stage=1;stage<=3;stage++){
  a.platform_control=(struct firmware_platform_control){0};retire_writes=0;reenter_write=stage;value=6;
  assert(!access(&a,0xcf9,false,&value)&&retire_writes==stage);
  assert(a.platform_control.failed&&!a.platform_control.busy&&!a.platform_control.reboot);
 }
 reenter_at=reenter_write=0;
 trace_retirement=false;write_failure=0;guest_flags=2;guest_blocking=0;
 const uint32_t reads_to_fail[]={0x0802,0x6820,0x4824,0x6822,0x681a,0x4016,0x4408};
 for(unsigned i=0;i<sizeof reads_to_fail/sizeof *reads_to_fail;i++){
  a.platform_control=(struct firmware_platform_control){0};read_failure=reads_to_fail[i];
  before=flush_a;unsigned old_writes=writes;value=6;
  assert(!access(&a,0xcf9,false,&value)&&writes==old_writes&&flush_a==before);
 }
 read_failure=0;
 uint64_t *bad_fields[]={&guest_flags,&guest_blocking,&guest_pending,&guest_dr7,&guest_event,&guest_vector,&guest_cs};
 const uint64_t bad_values[]={0x102,3,1,0,1,0x80000000,3};
 for(unsigned i=0;i<sizeof bad_fields/sizeof *bad_fields;i++){
  a.platform_control=(struct firmware_platform_control){0};uint64_t saved=*bad_fields[i];
  *bad_fields[i]=bad_values[i];before=flush_a;unsigned old_writes=writes;value=6;
  assert(!access(&a,0xcf9,false,&value)&&writes==old_writes&&flush_a==before);
  *bad_fields[i]=saved;
 }
 a.platform_control=(struct firmware_platform_control){0};
 uint64_t regs[15]={1};regs[3]=0xcfa;input=false;before=writes;
 assert(!persistent_cpu_config_probe(&a,regs,0x1000,UINT64_C(0xcfb)<<16,1));
 assert(writes==before&&!a.platform_control.cfb);
 puts("platform control: VM-local latches, reset request, backing flush, rebuild, failed commit and reentry PASS");
}
