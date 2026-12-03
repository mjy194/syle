#include "../../hvpp/vm/devices/hpet.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static uint64_t read_reg(struct hpet_device *s,uint64_t now,unsigned off,unsigned width){
 uint64_t v=UINT64_MAX;assert(hpet_access(s,now,off,width,false,&v));return v;
}
static void write_reg(struct hpet_device *s,uint64_t now,unsigned off,uint64_t v){
 assert(hpet_access(s,now,off,4,true,&v));
}
int main(void){
 struct hpet_device a,b;
 hpet_init(&a,true);hpet_init(&b,false);
 assert(read_reg(&a,0,0,8)==(UINT64_C(100000000)<<32|0x80860201));
 assert(read_reg(&b,0,4,4)==100000000);
 assert(read_reg(&a,0,0x104,4)==8&&read_reg(&b,0,0x104,4)==0);
 write_reg(&a,0,0x100,4);write_reg(&a,0,0x108,100);
 write_reg(&a,0,0x10,1);
 bool edge;
 assert(hpet_poll(&a,99,&edge)&&!edge);
 assert(hpet_poll(&a,100,&edge)&&edge);
 assert(hpet_poll(&a,100,&edge)&&!edge); /* edge has been consumed */
 assert(read_reg(&a,120,0xf0,4)==120);
 assert(read_reg(&b,120,0xf0,4)==0); /* independent clock state */
 uint64_t value=7;
 assert(!hpet_access(&a,120,0xf0,4,true,&value));
 write_reg(&a,120,0x10,0);
 assert(read_reg(&a,400,0xf0,4)==120);
 write_reg(&a,400,0xf0,UINT32_MAX-10);
 write_reg(&a,400,0x108,5);write_reg(&a,400,0x10,1);
 assert(hpet_poll(&a,415,&edge)&&!edge);
 assert(hpet_poll(&a,416,&edge)&&edge);
 assert(read_reg(&a,416,0xf0,4)==5);
 write_reg(&b,0,0x108,123);assert(read_reg(&b,0,0x108,4)==123);
 value=4;assert(!hpet_access(&b,0,0x100,4,true,&value));
 write_reg(&b,0,0x10,1);assert(hpet_poll(&b,1000,&edge)&&!edge);
 hpet_init(&a,true);
 write_reg(&a,0,0x100,4|8|64);write_reg(&a,0,0x108,100);write_reg(&a,0,0x108,20);
 write_reg(&a,0,0x10,1);
 assert(hpet_poll(&a,145,&edge)&&edge&&a.irq.deadline==160);
 assert(hpet_poll(&a,145,&edge)&&!edge);
 struct hpet_device before=a;
 const unsigned offsets[]={1,0xffc,4096,UINT32_MAX-7};
 for(unsigned i=0;i<sizeof offsets/sizeof*offsets;i++){
  value=9;assert(!hpet_access(&a,150,offsets[i],8,true,&value));
  assert(!memcmp(&before,&a,sizeof a)&&value==9);
 }
 value=9;assert(!hpet_access(&a,150,0,2,true,&value));
 write_reg(&a,150,0x10,0);write_reg(&a,200,0x10,1);
 before=a;assert(!hpet_poll(&a,199,&edge)&&!edge&&!memcmp(&before,&a,sizeof a));
 puts("HPET: explicit capabilities, independent clocks, wrap, periodic edge and rejection PASS");
}
