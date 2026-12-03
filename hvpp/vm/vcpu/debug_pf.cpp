#include "debug_pf.h"
#include "../../hv/event_fields.h"
bool vcpu_debug_pf_configure(struct vcpu_debug_pf *s,bool wanted,
 void *ctx,bool(*read)(void*,uint32_t,uint64_t*),bool(*write)(void*,uint32_t,uint64_t)){
 if(!s)return false;
 if(s->busy){s->failed=true;return false;}
 if(s->failed)return false;
 if(s->armed==wanted)return true;
 if(!read||!write)return false;
 uint64_t bitmap;
 s->busy=true;
 if(!read(ctx,0x4004,&bitmap)||s->failed||!s->busy){s->busy=false;return false;}
 const uint32_t fields[]={0x4006,0x4008,0x4004};
 const uint64_t values[]={wanted?UINT64_C(0x16):UINT64_C(0),0,wanted?(bitmap|0x4000):(bitmap&~UINT64_C(0x4000))};
 for(unsigned i=0;i<3;i++){
  if(!write(ctx,fields[i],values[i])||s->failed||!s->busy){
   s->failed=true;s->busy=false;return false;
  }
 }
 s->armed=wanted;s->busy=false;return true;
}
bool vcpu_debug_pf_stage(struct vcpu_debug_pf *s,uint64_t flags,
 uint32_t error,void *ctx,bool(*write)(void*,uint32_t,uint64_t)){
 if(!s)return false;
 if(s->busy){s->failed=true;return false;}
 if(s->failed||s->pending||!write)return false;
 const uint32_t fields[]={0x6820,0x4018,0x401a,0x4016};
 const uint64_t values[]={flags|0x10000,error,0,0x80000b0e};
 if(!vmx_event_fields_write(&s->failed,&s->busy,ctx,write,fields,values,4))return false;
 s->error=error;s->pending=true;return true;
}
bool vcpu_debug_pf_complete(struct vcpu_debug_pf *s,bool proven,
 uint64_t vector,void *ctx,bool(*write)(void*,uint32_t,uint64_t)){
 if(!s)return false;
 if(s->failed||s->busy||!s->pending||!write){s->failed=true;return false;}
 if(!proven||vector>UINT32_MAX||(vector&0x80000000u))return false;
 const uint32_t fields[]={0x4016,0x4018};
 const uint64_t values[]={0,0};
 if(!vmx_event_fields_write(&s->failed,&s->busy,ctx,write,fields,values,2))return false;
 s->pending=false;return true;
}
bool vcpu_debug_pf_entry(struct vcpu_debug_pf *s,void *ctx,bool(*read)(void*,uint32_t,uint64_t*)){
 if(!s)return false;
 if(s->busy){s->failed=true;return false;}
 if(s->failed)return false;
 if(!s->pending)return true;
 if(!read)return false;
 const uint32_t fields[]={0x4016,0x4018,0x401a};
 const uint64_t values[]={0x80000b0e,s->error,0};
 return vmx_event_fields_match(&s->failed,&s->busy,ctx,read,fields,values,3);
}
