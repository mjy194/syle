#include "../../hvpp/vm/devices/legacy_adapters.h"
#include "../../hvpp/vm/devices/pio_adapters.h"
#include "firmware_vm_fixture.h"
#include "../firmware_mmio_memory.h"
#include <assert.h>
#include <stdio.h>
static struct vm_device_state a_devices,b_devices;
VM_TEST_FIXTURE(a,&a_devices); VM_TEST_FIXTURE(b,&b_devices); static struct firmware_vm *selected;
static uint64_t flags,next_rip;
static unsigned translates,loads,ios,writes,outputs;
static bool bad_encoding,fail_map,fail_load,fail_write;
static size_t vm_instruction_fetch(struct firmware_vm *vm,uint64_t rip,uint8_t *bytes){assert(vm==selected);assert(rip==0x1000);bytes[0]=bad_encoding?0:0xf3;bytes[1]=0x6e;return 2;}
static bool rd(uint32_t field,uint64_t *value){
 *value=field==0x4816?0x2000:field==0x0802?8:field==0x6820?flags:0;return true;
}
static bool irq_write(void *ctx,uint32_t field,uint64_t value){(void)ctx;assert(field==0x681e);writes++;next_rip=value;return !fail_write;}
bool fmm_translate(const struct fmm_memory *m,uint64_t linear,enum fmm_access access,uint64_t *gpa){
 assert(m->memory==selected->memory&&access==FMM_READ&&linear==0x2000);translates++;*gpa=0x3000;return !fail_map;
}
bool fwm_read_ram(struct firmware_memory *m,uint64_t gpa,void *out,size_t size){assert(m==selected->memory&&gpa==0x3000&&size==1);loads++;*(uint8_t*)out=0x41;return !fail_load;}
bool lpd_uart_io(struct lpd_domain *d,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len,void *ctx,bool(*write)(void*,uint32_t,uint64_t)){
 assert(d==&selected->devices->state->legacy&&g[0]==0x41&&rip==0x1000&&q==0x3f80000&&len==1);ios++;return write(ctx,0x681e,rip+1);
}
bool lpd_recv(struct lpd_domain *d,bool *available,uint8_t *value){assert(d==&selected->devices->state->legacy);*available=true;*value=0x41;return true;}
static void console_live_byte(uint8_t value){assert(value==0x41);outputs++;}
#include "vm/legacy_disk_runtime.h"
static size_t disk_uart_fetch(void *ctx,uint64_t rip,uint8_t *bytes){return vm_instruction_fetch(ctx,rip,bytes);}
static bool disk_uart_outs(struct firmware_vm *vm,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 const struct syle_uart_io io={.ctx=vm,.fetch=disk_uart_fetch,.rd=rd,.write=irq_write,.output=console_live_byte};
 return syle_uart_outs(vm->memory,&vm->devices->state->legacy,&io,g,rip,q,len);
}
static bool disk_uart_io(struct firmware_vm *vm,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 const struct syle_uart_io io={.ctx=vm,.fetch=disk_uart_fetch,.rd=rd,.write=irq_write,.output=console_live_byte};
 return syle_uart_io(vm->memory,&vm->devices->state->legacy,&io,g,rip,q,len);
}
static void reset(struct firmware_vm *vm){selected=vm;flags=next_rip=0;translates=loads=ios=writes=outputs=0;bad_encoding=fail_map=fail_load=fail_write=false;}
int main(void){
 for(unsigned vm=0;vm<2;vm++)for(unsigned backward=0;backward<2;backward++)for(unsigned count=0;count<3;count++){
  reset(vm?&b:&a);flags=backward?0x400:0;
  uint64_t g[15]={0};g[0]=0x99;g[2]=count;g[3]=0x3f8;g[4]=0x2000;
  assert(disk_uart_outs(selected,g,0x1000,0x3f80030,2));
  assert(writes==1&&next_rip==(count>1?0x1000:0x1002));
  assert(g[0]==0x99&&g[2]==(count?count-1:0)&&g[4]==(count?(backward?0x1fff:0x2001):0x2000));
  assert(ios==(count!=0)&&outputs==(count!=0)&&translates==(count!=0));
 }
 for(unsigned failure=0;failure<4;failure++){
  reset(&b);uint64_t g[15]={0};g[2]=2;g[3]=0x3f8;g[4]=0x2000;
  bad_encoding=failure==0;fail_map=failure==1;fail_load=failure==2;fail_write=failure==3;
  assert(!disk_uart_outs(&b,g,0x1000,0x3f80030,2));
  assert(g[2]==2&&g[4]==0x2000&&!outputs);
  assert(ios==(failure==3));
 }
 for(unsigned vm=0;vm<2;vm++){
  reset(vm?&b:&a);uint64_t g[15]={0x41};g[3]=0x3f8;
  assert(disk_uart_io(selected,g,0x1000,0x3f80000,1));
  assert(ios==1&&writes==1&&next_rip==0x1001&&outputs==1&&!translates);
 }
 puts("UART REP OUTSB: VM selection, forward/backward single-byte retirement, count/RIP handling and failure propagation PASS");
}
