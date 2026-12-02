#include "firmware_wbinvd.h"
#include "arch/x86/vmx/retire.h"
static bool canonical(uint64_t v){return (v>>47)==0||(v>>47)==0x1ffff;}
static bool begin(struct fwb_state*s,bool exclusive){
 if(!exclusive||!s||s->failed)return false;
 if(s->busy){s->failed=true;return false;}
 s->busy=true;return true;
}
static bool finish(struct fwb_state*s,bool ok){
 if(!ok)s->failed=true;
 s->busy=false;return !s->failed;
}
bool fwb_effect(struct fwb_state*s,bool exclusive,void*ctx,
 bool(*effect)(void*),bool(*retire)(void*)){
 if(!begin(s,exclusive))return false;
 return finish(s,effect&&retire&&effect(ctx)&&!s->failed&&retire(ctx)&&!s->failed);
}
bool fwb_apply_retire(struct fwb_state*s,uint32_t reason,uint64_t q,uint64_t rip,
 unsigned length,unsigned cpl,const uint8_t*instruction,size_t available,
 const struct vmx_retirement*r,bool exclusive,bool admitted,void*ctx,bool(*sample)(void*),bool(*maintain)(void*),bool(*write)(void*,uint32_t,uint64_t)){
 if(!begin(s,exclusive))return false;
 if(!r)return finish(s,false);
 const uint64_t flags=r->flags,blocking=r->blocking;
 if(!vmx_quiet_retirement_valid(flags,blocking)||
 !admitted||reason!=54||q||length!=2||cpl||!instruction||available<2||
 instruction[0]!=0x0f||instruction[1]!=0x09||!canonical(rip)||rip>UINT64_MAX-2||
 !canonical(rip+2)||!sample||!maintain||!write||
 !sample(ctx)||s->failed||!maintain(ctx)||s->failed||
 !sample(ctx)||s->failed||!vmx_retire(flags,blocking,rip+2,&s->failed,&s->busy,ctx,write)){
  return finish(s,false);
 }
 return finish(s,true);
}

bool fwb_apply(struct fwb_state*s,uint32_t reason,uint64_t q,uint64_t rip,
 unsigned length,unsigned cpl,const uint8_t*instruction,size_t available,
 bool exclusive,bool admitted,void*ctx,bool(*sample)(void*),bool(*maintain)(void*),bool(*write)(void*,uint32_t,uint64_t)){
 const struct vmx_retirement retirement={.flags=2};
 return fwb_apply_retire(s,reason,q,rip,length,cpl,instruction,available,
                         &retirement,exclusive,admitted,ctx,sample,maintain,write);
}
