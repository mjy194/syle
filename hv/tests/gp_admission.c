#include "../core/firmware_vcpu.h"
#include <assert.h>
#include <stdio.h>
static unsigned reads,writes,fail;
static uint64_t entry;
static bool readable=true;
static bool rd(uint32_t field,uint64_t *value){assert(field==0x4016);reads++;*value=entry;return readable;}
static bool pic_write(void *ctx,uint32_t field,uint64_t value){
 (void)ctx;
 const uint32_t fields[]={0x6820,0x4018,0x401a,0x4016};
 const uint64_t values[]={0x10202,0,0,0x80000b0d};
 assert(writes<4&&field==fields[writes]&&value==values[writes]);
 return ++writes!=fail;
}
#include "../../hvpp/boot/exception_handler.h"
static bool rd_cb(void *ctx,uint32_t field,uint64_t *value){(void)ctx;return rd(field,value);}
static bool firmware_inject_gp(struct firmware_vcpu_execution *vcpu,uint64_t flags){
 return syle_exception_inject_gp(&vcpu->gp,vcpu->legacy_pic.runtime.inflight,vcpu->irq_window.armed,
                                 vcpu->legacy_pic.window,flags,0,rd_cb,pic_write);
}
static struct firmware_vcpu_execution a,b;
static void reset(void){a=(struct firmware_vcpu_execution){0};b=a;reads=writes=fail=0;entry=0;readable=true;}
int main(void){
 for(unsigned condition=0;condition<8;condition++){
  reset();
  switch(condition){
   case 0:a.gp.pending=true;break;
   case 1:a.gp.failed=true;break;
   case 2:a.gp.busy=true;break;
   case 3:a.legacy_pic.runtime.inflight=true;break;
   case 4:a.irq_window.armed=true;break;
   case 5:a.legacy_pic.window=true;break;
   case 6:entry=0x80000020;break;
   case 7:readable=false;break;
  }
  assert(!firmware_inject_gp(&a,0x202)&&!writes);
  assert(reads==(condition>=6));
  if(condition==2)assert(a.gp.failed);
  assert(!b.gp.pending&&!b.gp.failed);
 }
 for(unsigned at=0;at<=4;at++){
  reset();fail=at;
  assert(firmware_inject_gp(&b,0x202)==(at==0));
  assert(reads==1&&writes==(at?at:4));
  assert(b.gp.pending==(at==0)&&b.gp.failed==(at!=0));
  assert(!a.gp.pending&&!a.gp.failed);
  assert(!firmware_inject_gp(&b,0x202)&&reads==1);
 }
 puts("GP admission: selected vCPU, competing event owners, read failure, partial submission and no replay PASS");
}
