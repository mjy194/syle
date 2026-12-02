#include "gp_event.h"
#include "../arch/x86/vmx/event_fields.h"
bool vcpu_gp_stage(struct vcpu_gp_event*s,uint64_t flags,void*c,bool(*w)(void*,uint32_t,uint64_t)){
 if(!s)return false;
 if(s->busy){s->failed=true;return false;}
 if(s->failed||s->pending||!w)return false;
 const uint32_t fields[]={0x6820,0x4018,0x401a,0x4016};
 const uint64_t values[]={flags|0x10000,0,0,0x80000b0d};
 if(!vmx_event_fields_write(&s->failed,&s->busy,c,w,fields,values,4))return false;
 s->pending=true;return true;
}
bool vcpu_gp_complete(struct vcpu_gp_event*s,bool proven,uint32_t vector,uint32_t interruption,void*c,bool(*w)(void*,uint32_t,uint64_t)){
 if(!s)return false;
 if(s->failed||s->busy||!s->pending||!w){s->failed=true;return false;}
 if(!proven||((vector|interruption)&0x80000000u))return false;
 const uint32_t fields[]={0x4016,0x4018,0x401a};
 const uint64_t values[]={0,0,0};
 if(!vmx_event_fields_write(&s->failed,&s->busy,c,w,fields,values,3))return false;
 s->pending=false;return true;
}
bool vcpu_gp_entry(struct vcpu_gp_event *s,void *ctx,bool(*read)(void*,uint32_t,uint64_t*)){
 if(!s)return false;
 if(s->busy){s->failed=true;return false;}
 if(s->failed)return false;
 if(!s->pending)return true;
 if(!read)return false;
 const uint32_t fields[]={0x4016,0x4018,0x401a};
 const uint64_t values[]={0x80000b0d,0,0};
 return vmx_event_fields_match(&s->failed,&s->busy,ctx,read,fields,values,3);
}
