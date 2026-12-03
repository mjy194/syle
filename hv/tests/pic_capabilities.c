#include "../../hvpp/vm/devices/pic/master.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static void start(struct pic_master_04 *s){
 const uint8_t ports[]={32,33,33,33},values[]={17,48,4,1};
 for(unsigned i=0;i<4;i++){uint8_t v=values[i];assert(pm04_access(s,ports[i],true,&v,true));}
}
int main(void){
 struct pic_master_04 base;assert(pm04_init(&base,1,0,false));
 for(unsigned sources=0;sources<256;sources++){
  struct pic_master_04 s=base;
  bool supported=sources==17||sources==25||sources==49||sources==57;
  assert(pm04_init_sources(&s,2,0,false,sources)==supported);
  if(!supported){assert(!memcmp(&s,&base,sizeof s));continue;}
  start(&s);
  for(unsigned imr=0;imr<256;imr++){
   struct pic_master_04 copy=s;uint8_t value=imr;
   bool allowed=(imr&(uint8_t)~(sources|4u))==(uint8_t)~(sources|4u);
   assert(pm04_access(&copy,33,true,&value,true)==allowed);
   if(!allowed)assert(!memcmp(&copy,&s,sizeof s));
  }
  assert(pm04_pulse3(&s,2)==((sources&8)!=0));
  assert(pm04_level5(&s,2,true)==((sources&32)!=0));
  start(&s);assert(s.sources==sources);
  assert(!pm04_pulse3(&base,1)&&!pm04_level5(&base,1,true));
 }
 assert(!pm04_pulse3(0,1)&&!pm04_level5(0,1,true));
 puts("PIC capabilities: instance isolation, source/mask matrix, rejected init preservation and ICW retention PASS");
}
