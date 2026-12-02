#include "channel2.h"
static bool advance(struct lpit2*p,uint64_t tick){
 if(!p||p->failed||tick<p->ticks)return false;
 uint64_t elapsed=tick-p->ticks;p->ticks=tick;
 if(p->programmed&&!p->waiting){
  if(p->loading&&elapsed){p->count=p->reload;p->loading=false;elapsed--;}
  if(!p->loading&&p->gate&&elapsed){
   if(elapsed>=p->count)p->out=true;
   p->count=(uint32_t)((p->count-(elapsed&65535))&65535);
  }
 }return true;
}
bool lpit2_init(struct lpit2*p,uint64_t tick){if(!p)return false;*p=(struct lpit2){.ticks=tick};return true;}
bool lpit2_advance(struct lpit2*p,uint64_t tick){
 if(!p)return false;
 struct lpit2 next=*p;if(!advance(&next,tick))return false;
 *p=next;return true;
}
bool lpit2_access(struct lpit2*p,uint16_t port,bool write,uint8_t*v,uint64_t tick){
 if(!p||!v)return false;
 struct lpit2 n=*p;uint8_t value=*v;
 if(!advance(&n,tick))return false;
 if(port==0x61){
  if(write){if(value&~0x23u)return false;n.gate=!!(value&1);n.speaker=!!(value&2);}
  else value=(uint8_t)(n.gate|(n.speaker<<1)|(n.out<<5));
 }else if(port==0x43){
  if(!write||value!=0xb0)return false;
  n.programmed=true;n.waiting=true;n.loading=false;n.out=false;n.write_high=false;n.read_high=false;
 }else if(port==0x42){
  if(!n.programmed)return false;
  if(write){
   if(!n.write_high){n.low=value;n.write_high=true;n.waiting=true;n.loading=false;n.out=false;}
   else {n.reload=((uint32_t)value<<8)|n.low;if(!n.reload)n.reload=65536;
    n.write_high=false;n.waiting=false;n.loading=true;n.out=false;}
  }else {if(n.waiting)return false;value=(uint8_t)(n.count>>(n.read_high?8:0));n.read_high=!n.read_high;}
 }else return false;
 *p=n;*v=value;return true;
}
