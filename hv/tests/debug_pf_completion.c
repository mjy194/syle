#include "../../hvpp/vm/vcpu/debug_pf.h"
#include <assert.h>
#include <stdio.h>
struct sink {struct vcpu_debug_pf *state;unsigned writes,fail,reenter;};
static bool write_field(void *ctx,uint32_t field,uint64_t value){
 struct sink *sink=ctx;
 assert(field==(sink->writes?0x4018:0x4016)&&!value&&sink->state->pending);
 sink->writes++;
 if(sink->writes==sink->reenter)
  assert(!vcpu_debug_pf_complete(sink->state,false,0,ctx,write_field));
 return sink->writes!=sink->fail;
}
static bool stage_write(void *ctx,uint32_t field,uint64_t value){
 struct sink *sink=ctx;
 const uint32_t fields[]={0x6820,0x4018,0x401a,0x4016};
 const uint64_t values[]={0x10202,5,0,0x80000b0e};
 assert(sink->writes<4&&field==fields[sink->writes]&&value==values[sink->writes]);
 assert(!sink->state->pending&&sink->state->error==7);
 sink->writes++;
 if(sink->writes==sink->reenter)
  assert(!vcpu_debug_pf_stage(sink->state,0x202,5,ctx,stage_write));
 return sink->writes!=sink->fail;
}
static void stage_tests(void){
 for(unsigned recurse=0;recurse<2;recurse++)for(unsigned at=1;at<=4;at++){
  struct vcpu_debug_pf state={.armed=true,.error=7};
  struct sink sink={.state=&state,.fail=recurse?0:at,.reenter=recurse?at:0};
  assert(!vcpu_debug_pf_stage(&state,0x202,5,&sink,stage_write));
  assert(sink.writes==at&&state.failed&&!state.pending&&!state.busy&&state.error==7&&state.armed);
  assert(!vcpu_debug_pf_stage(&state,0x202,5,&sink,stage_write)&&sink.writes==at);
 }
 struct vcpu_debug_pf state={.armed=true,.error=7};struct sink sink={.state=&state};
 assert(!vcpu_debug_pf_stage(0,0x202,5,&sink,stage_write));
 assert(!vcpu_debug_pf_stage(&state,0x202,5,&sink,0)&&!sink.writes);
 assert(vcpu_debug_pf_stage(&state,0x202,5,&sink,stage_write));
 assert(state.pending&&state.error==5&&!state.failed&&!state.busy&&state.armed);
 assert(!vcpu_debug_pf_stage(&state,0x202,5,&sink,stage_write)&&sink.writes==4);
}
struct entry_source {struct vcpu_debug_pf *state;unsigned calls,fail,mismatch,reenter;};
static bool entry_read(void *ctx,uint32_t field,uint64_t *value){
 struct entry_source *source=ctx;
 const uint32_t fields[]={0x4016,0x4018,0x401a};
 const uint64_t values[]={0x80000b0e,5,0};
 assert(source->calls<3&&field==fields[source->calls]);
 *value=values[source->calls++];
 if(source->calls==source->mismatch)*value^=1;
 if(source->calls==source->reenter)assert(!vcpu_debug_pf_entry(source->state,ctx,entry_read));
 return source->calls!=source->fail;
}
static void entry_tests(void){
 for(unsigned kind=0;kind<3;kind++)for(unsigned at=1;at<=3;at++){
  struct vcpu_debug_pf state={.pending=true,.error=5};struct entry_source source={.state=&state};
  if(kind==0)source.fail=at;else if(kind==1)source.mismatch=at;else source.reenter=at;
  assert(!vcpu_debug_pf_entry(&state,&source,entry_read));
  assert(source.calls==at&&state.pending&&state.error==5&&!state.busy&&state.failed==(kind==2));
 }
 struct vcpu_debug_pf state={0};struct entry_source source={.state=&state};
 assert(vcpu_debug_pf_entry(&state,0,0));state.pending=true;state.error=5;
 assert(!vcpu_debug_pf_entry(&state,0,0)&&state.pending&&!state.failed);
 assert(vcpu_debug_pf_entry(&state,&source,entry_read)&&source.calls==3&&state.pending&&!state.busy);
 assert(!vcpu_debug_pf_entry(0,&source,entry_read));
}
int main(void){
 stage_tests();entry_tests();
 for(unsigned recurse=0;recurse<2;recurse++)for(unsigned at=1;at<=2;at++){
  struct vcpu_debug_pf state={.armed=true,.pending=true,.error=7};
  struct sink sink={.state=&state,.fail=recurse?0:at,.reenter=recurse?at:0};
  assert(!vcpu_debug_pf_complete(&state,true,0,&sink,write_field));
  assert(sink.writes==at&&state.pending&&state.failed&&!state.busy&&state.armed&&state.error==7);
  assert(!vcpu_debug_pf_complete(&state,true,0,&sink,write_field)&&sink.writes==at);
 }
 const uint64_t vector[]={0,0x80000b0e,UINT64_C(1)<<32};
 for(unsigned i=0;i<3;i++){
  struct vcpu_debug_pf state={.pending=true};struct sink sink={.state=&state};
  assert(!vcpu_debug_pf_complete(&state,i!=0,vector[i],&sink,write_field));
  assert(!state.failed&&state.pending&&!sink.writes);
  assert(vcpu_debug_pf_complete(&state,true,0x7fffffff,&sink,write_field));
  assert(!state.pending&&!state.busy&&!state.failed&&sink.writes==2);
 }
 struct vcpu_debug_pf state={0};struct sink sink={.state=&state};
 assert(!vcpu_debug_pf_complete(&state,true,0,&sink,write_field)&&state.failed&&!sink.writes);
 state=(struct vcpu_debug_pf){.pending=true};
 assert(!vcpu_debug_pf_complete(&state,true,0,&sink,0)&&state.failed&&state.pending);
 assert(!vcpu_debug_pf_complete(0,true,0,&sink,write_field));
 puts("debug PF submission/completion: proof/vectoring, partial writes, reentry, retained ownership and no replay PASS");
}
