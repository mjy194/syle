#include "pit2_io.h"
static bool canonical(uint64_t x){return (x>>47)==0||(x>>47)==0x1ffff;}
static bool span(uint64_t rip,unsigned n){return canonical(rip)&&rip<=UINT64_MAX-n&&canonical(rip+n);}
enum lpit_result lpit2_io(struct lpit2*p,uint64_t g[15],uint64_t rip,unsigned cpl,uint32_t reason,uint64_t q,unsigned len,uint64_t tick,void*c,bool(*w)(void*,uint32_t,uint64_t)){
 if(!p||!g||!w||p->failed||cpl||reason!=30||(q&~UINT64_C(0xffff0048)))return LPIT_REJECTED;
 bool immediate=!!(q&64),write=!(q&8);unsigned port=(unsigned)(q>>16);
 if(len!=(immediate?2u:1u)||!span(rip,len)||(!immediate&&(uint16_t)g[3]!=port)||
 (immediate&&port>255))return LPIT_REJECTED;
 struct lpit2 next=*p;uint8_t v=(uint8_t)g[0];if(!lpit2_access(&next,(uint16_t)port,write,&v,tick))return LPIT_REJECTED;
 if(!w(c,0x681e,rip+len)){p->failed=true;return LPIT_FATAL;}
 *p=next;if(!write)g[0]=(g[0]&~UINT64_C(255))|v;return LPIT_COMMITTED;
}
enum lpit_result lpit2_rdtsc(struct lpit2*p,uint64_t g[15],uint64_t rip,unsigned cpl,uint32_t reason,unsigned len,uint64_t tick,void*c,bool(*w)(void*,uint32_t,uint64_t)){
 if(!p||!g||!w||p->failed||(cpl!=0&&cpl!=3)||reason!=16||len!=2||tick>UINT64_MAX/1000||!span(rip,len))return LPIT_REJECTED;
 struct lpit2 next=*p;if(!lpit2_advance(&next,tick))return LPIT_REJECTED;
 if(!w(c,0x681e,rip+2)){p->failed=true;return LPIT_FATAL;}
 *p=next;uint64_t tsc=tick*1000;g[0]=(uint32_t)tsc;g[3]=(uint32_t)(tsc>>32);return LPIT_COMMITTED;
}
