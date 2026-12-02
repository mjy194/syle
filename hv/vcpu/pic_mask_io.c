#include "pic_mask_io.h"
static bool canonical(uint64_t x){return (x>>47)==0||(x>>47)==0x1ffff;}
bool lpic_io_flags(struct lpic_state*s,uint64_t g[15],uint64_t rip,unsigned cpl,
 uint64_t reason,uint64_t q,unsigned length,uint64_t flags,void*ctx,bool(*write)(void*,uint32_t,uint64_t)){
 if(!s||s->failed)return false;
 bool ok=false;
 if(!g||!write||!lpic_entry_ok(s,flags)||cpl||reason!=30||q&~UINT64_C(0xffff0048)||
 !canonical(rip)||rip>UINT64_MAX-length||!canonical(rip+length))goto done;
 unsigned port=q>>16;bool input=q&8,immediate=q&64;
 if(immediate?(length!=2):(length!=1||(uint16_t)g[3]!=port))goto done;
 struct lpic_state next=*s;uint8_t value=g[0];
 if(!lpic_access(&next,port,!input,&value,flags)||!write(ctx,0x681e,rip+length))goto done;
 *s=next;if(input)g[0]=(g[0]&~UINT64_C(255))|value;ok=true;
done:if(!ok)s->failed=true;return ok;
}
bool lpic_io(struct lpic_state*s,uint64_t g[15],uint64_t rip,unsigned cpl,uint64_t reason,uint64_t q,unsigned len,void*ctx,bool(*w)(void*,uint32_t,uint64_t)){
 return lpic_io_flags(s,g,rip,cpl,reason,q,len,1u<<9,ctx,w);
}
