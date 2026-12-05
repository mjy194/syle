#include "../core/firmware_vcpu.h"
#include <assert.h>
#include <stdio.h>
static struct firmware_vcpu_execution a,b;
static unsigned reads,writes,fail;
#include "../../hvpp/vm/vcpu/ext/debug_pf.h"
static bool host_debug_pf_armed(void){return false;}
static void stop(unsigned id,struct firmware_vcpu_execution *vcpu,uint64_t address,uint64_t error){
 (void)id;(void)vcpu;(void)address;(void)error;assert(false);
}
static bool rd(uint32_t field,uint64_t *value){
 reads++;
 switch(field){
 case 0x4404:*value=0x80000b0e;break;
 case 0x4406:*value=5;break;
 case 0x4408:case 0x4016:case 0x0802:*value=0;break;
 case 0x6820:*value=0x202;break;
 default:assert(false);
 }
 return true;
}
static bool pic_write(void *ctx,uint32_t field,uint64_t value){
 (void)ctx;
 const uint32_t fields[]={0x6820,0x4018,0x401a,0x4016};
 const uint64_t values[]={0x10202,5,0,0x80000b0e};
 assert(writes<4&&field==fields[writes]&&value==values[writes]);
 assert(b.native.cr2==0x1234&&!b.debug_pf.pending&&b.debug_pf.error==7);
 return ++writes!=fail;
}
static bool debug_pf_exit(unsigned id,struct firmware_vcpu_execution *vcpu,uint64_t address){
 const struct syle_debug_pf_ops ops={rd,pic_write,host_debug_pf_armed,stop};
 return syle_debug_pf_exit(id,vcpu,address,&ops);
}
static void reset(void){
 a=(struct firmware_vcpu_execution){0};b=a;b.native.cr2=0x1234;b.debug_pf.error=7;
 reads=writes=fail=0;
}
int main(void){
 for(unsigned at=0;at<=4;at++){
  reset();fail=at;
  assert(debug_pf_exit(1,&b,0x4567)==(at==0));
  assert(writes==(at?at:4)&&reads==6);
  assert(b.native.cr2==(at?0x1234:0x4567)&&b.debug_pf.error==(at?7u:5u));
  assert(b.debug_pf.pending==(at==0)&&b.debug_pf.failed==(at!=0));
  assert(!a.native.cr2&&!a.debug_pf.pending&&!a.debug_pf.failed);
  assert(!debug_pf_exit(1,&b,0x4567)&&reads==6);
 }
 for(unsigned mode=0;mode<6;mode++){
  reset();
  switch(mode){
   case 0:b.gp.pending=true;break;
   case 1:b.gp.failed=true;break;
   case 2:b.gp.busy=true;break;
   case 3:b.debug_pf.pending=true;break;
   case 4:b.debug_pf.failed=true;break;
   case 5:b.debug_pf.busy=true;break;
  }
  assert(!debug_pf_exit(1,&b,0x4567)&&!reads&&!writes);
  if(mode==5)assert(b.debug_pf.failed);
 }
 puts("debug PF adapter: selected vCPU, CR2/error publication, competing GP ownership and failed replay rejection PASS");
}
