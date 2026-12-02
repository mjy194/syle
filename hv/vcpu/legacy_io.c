#include "legacy_io.h"
static bool canon(uint64_t x){return (x>>47)==0||(x>>47)==0x1ffff;}
static bool io_ok(uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){return g&&!(q&~UINT64_C(0xffff0048))&&((q&64)?len==2:(len==1&&(uint16_t)g[3]==(q>>16)))&&canon(rip)&&rip<=UINT64_MAX-len&&canon(rip+len);}
static bool idle(const struct lpd_domain*d){return lpd_valid(d)&&!d->master.reserved.serial;}
/* Device preparation has no external effect. Caller retains execution failure
 * ownership if RIP cannot be committed; no device/GPR state is published. */
static bool retire(struct lpd_domain*d,const struct lpd_domain*n,uint64_t g[15],uint64_t q,uint64_t next_rip,uint8_t value,void*x,bool(*w)(void*,uint32_t,uint64_t)){
 if(!w(x,0x681e,next_rip))return false;
 *d=*n;lpd_bind(d);
 if(q&8)g[0]=(g[0]&~UINT64_C(255))|value;
 return true;
}
bool lpd_ports(struct lpd_domain*d,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len,uint64_t flags,void*x,bool(*w)(void*,uint32_t,uint64_t)){
 if(!idle(d)||!w||!io_ok(g,rip,q,len))return false;
 struct lpd_domain n=*d;lpd_bind(&n);uint8_t value=g[0];
 if(!lpd_pic_access(&n,q>>16,!(q&8),&value,flags))return false;
 return retire(d,&n,g,q,rip+len,value,x,w);
}
bool lpd_pit_io(struct lpd_domain*d,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len,uint64_t tick,void*x,bool(*w)(void*,uint32_t,uint64_t)){
 if(!idle(d)||!w||!io_ok(g,rip,q,len))return false;
 struct lpd_domain n=*d;lpd_bind(&n);uint8_t value=g[0];
 if(!lpd_pit_access(&n,tick,q>>16,!(q&8),&value))return false;
 return retire(d,&n,g,q,rip+len,value,x,w);
}
bool lpd_uart_io(struct lpd_domain*d,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len,void*x,bool(*w)(void*,uint32_t,uint64_t)){
 /* COM1 retains its supported DX byte encoding; immediate I/O is not admitted. */
 if(!idle(d)||!w||(q&64)||!io_ok(g,rip,q,len))return false;
 struct lpd_domain n=*d;lpd_bind(&n);uint8_t value=g[0];
 if(!lpd_uart_access(&n,q>>16,!(q&8),&value))return false;
 return retire(d,&n,g,q,rip+len,value,x,w);
}
