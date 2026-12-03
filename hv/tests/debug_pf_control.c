#include "../../hvpp/vm/vcpu/debug_pf.h"
#include <assert.h>
#include <stdio.h>
struct sink {struct vcpu_debug_pf *state;unsigned calls,fail,reenter;bool wanted;uint64_t bitmap;};
static bool read_field(void*,uint32_t,uint64_t*);
static bool write_field(void*,uint32_t,uint64_t);
static bool touch(struct sink *s){
 s->calls++;
 if(s->calls==s->reenter)
  assert(!vcpu_debug_pf_configure(s->state,s->wanted,s,read_field,write_field));
 return s->calls!=s->fail;
}
static bool read_field(void *ctx,uint32_t field,uint64_t *value){
 struct sink *s=ctx;assert(!s->calls&&field==0x4004);*value=s->bitmap;return touch(s);
}
static bool write_field(void *ctx,uint32_t field,uint64_t value){
 struct sink *s=ctx;
 const uint32_t fields[]={0x4006,0x4008,0x4004};
 const uint64_t values[]={s->wanted?0x16:0,0,s->wanted?s->bitmap|0x4000:s->bitmap&~UINT64_C(0x4000)};
 assert(s->calls>=1&&s->calls<=3&&field==fields[s->calls-1]&&value==values[s->calls-1]);
 assert(s->state->armed!=s->wanted&&s->state->pending&&s->state->error==5);
 return touch(s);
}
int main(void){
 for(unsigned enabled=0;enabled<2;enabled++){
  for(unsigned recurse=0;recurse<2;recurse++)for(unsigned at=1;at<=4;at++){
   struct vcpu_debug_pf state={.armed=!enabled,.pending=true,.error=5};
   struct sink sink={.state=&state,.wanted=enabled,.bitmap=0xdeadbeef,.fail=recurse?0:at,.reenter=recurse?at:0};
   assert(!vcpu_debug_pf_configure(&state,enabled,&sink,read_field,write_field));
   assert(sink.calls==at&&state.armed!=enabled&&state.pending&&state.error==5&&!state.busy);
   assert(state.failed==(recurse||at>1));
   if(state.failed)assert(!vcpu_debug_pf_configure(&state,enabled,&sink,read_field,write_field)&&sink.calls==at);
   else {sink.calls=sink.fail=0;assert(vcpu_debug_pf_configure(&state,enabled,&sink,read_field,write_field));}
  }
  struct vcpu_debug_pf state={.armed=!enabled,.pending=true,.error=5};
  struct sink sink={.state=&state,.wanted=enabled,.bitmap=0xdeadbeef};
  assert(vcpu_debug_pf_configure(&state,enabled,&sink,read_field,write_field));
  assert(state.armed==enabled&&state.pending&&state.error==5&&!state.failed&&!state.busy&&sink.calls==4);
  assert(vcpu_debug_pf_configure(&state,enabled,0,0,0));
 }
 assert(!vcpu_debug_pf_configure(0,true,0,0,0));
 puts("debug PF controls: enable/disable, bitmap preservation, publication, read retry, partial writes and reentry PASS");
}
