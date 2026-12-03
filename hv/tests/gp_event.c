#include "../../hvpp/vm/vcpu/gp_event.h"
#include <assert.h>
#include <stdio.h>
struct stage_sink {struct vcpu_gp_event *state;unsigned n,fail,reenter;};
static bool stage_write(void *context,uint32_t field,uint64_t value){
 struct stage_sink *sink=context;
 const uint32_t fields[]={0x6820,0x4018,0x401a,0x4016};
 const uint64_t values[]={0x10202,0,0,0x80000b0d};
 assert(sink->n<4&&field==fields[sink->n]&&value==values[sink->n]);
 sink->n++;
 if(sink->n==sink->reenter)
  assert(!vcpu_gp_stage(sink->state,0x202,context,stage_write));
 return sink->n!=sink->fail;
}
static void stage_tests(void){
 for(unsigned recurse=0;recurse<2;recurse++)for(unsigned at=1;at<=4;at++){
  struct vcpu_gp_event state={0};struct stage_sink sink={.state=&state};
  if(recurse)sink.reenter=at;else sink.fail=at;
  assert(!vcpu_gp_stage(&state,0x202,&sink,stage_write));
  assert(sink.n==at&&state.failed&&!state.pending&&!state.busy);
  assert(!vcpu_gp_stage(&state,0x202,&sink,stage_write)&&sink.n==at);
 }
 struct vcpu_gp_event state={0};struct stage_sink sink={.state=&state};
 assert(!vcpu_gp_stage(0,0x202,&sink,stage_write)&&!sink.n);
 assert(!vcpu_gp_stage(&state,0x202,&sink,0)&&!sink.n);
 assert(vcpu_gp_stage(&state,0x202,&sink,stage_write)&&state.pending&&!state.failed&&!state.busy);
 assert(!vcpu_gp_stage(&state,0x202,&sink,stage_write)&&sink.n==4);
}
static bool complete_write(void *context,uint32_t field,uint64_t value){
 struct stage_sink *sink=context;
 const uint32_t fields[]={0x4016,0x4018,0x401a};
 assert(sink->n<3&&field==fields[sink->n]&&!value&&sink->state->pending);
 sink->n++;
 if(sink->n==sink->reenter)assert(!vcpu_gp_complete(sink->state,true,0,0,context,complete_write));
 return sink->n!=sink->fail;
}
static void complete_tests(void){
 for(unsigned recurse=0;recurse<2;recurse++)for(unsigned at=1;at<=3;at++){
  struct vcpu_gp_event state={.pending=true};struct stage_sink sink={.state=&state};
  if(recurse)sink.reenter=at;else sink.fail=at;
  assert(!vcpu_gp_complete(&state,true,0,0,&sink,complete_write));
  assert(sink.n==at&&state.failed&&state.pending&&!state.busy);
  assert(!vcpu_gp_complete(&state,true,0,0,&sink,complete_write)&&sink.n==at);
 }
 struct vcpu_gp_event state={.pending=true};struct stage_sink sink={.state=&state};
 assert(vcpu_gp_complete(&state,true,0,0,&sink,complete_write)&&!state.pending&&!state.failed&&!state.busy);
 assert(sink.n==3);
 assert(!vcpu_gp_complete(&state,true,0,0,&sink,complete_write)&&state.failed&&sink.n==3);
 state=(struct vcpu_gp_event){.pending=true};
 assert(!vcpu_gp_complete(&state,true,0,0,&sink,0)&&state.pending&&state.failed);
 assert(!vcpu_gp_complete(0,true,0,0,&sink,complete_write));
}
static void evidence_tests(void){
 for(unsigned i=0;i<3;i++){
  struct vcpu_gp_event state={.pending=true};struct stage_sink sink={.state=&state};
  assert(!vcpu_gp_complete(&state,i!=0,i==1?0x80000b0d:0,i==2?0x80000020:0,&sink,complete_write));
  assert(state.pending&&!state.failed&&!state.busy&&!sink.n);
  /* Undefined payload bits without the valid bit do not describe an event. */
  assert(vcpu_gp_complete(&state,true,0x7fffffff,0x7fffffff,&sink,complete_write));
  assert(!state.pending&&sink.n==3);
 }
 struct vcpu_gp_event state={.pending=true,.busy=true};struct stage_sink sink={.state=&state};
 assert(!vcpu_gp_complete(&state,false,0,0,&sink,complete_write));
 assert(state.failed&&state.pending&&state.busy&&!sink.n);
}
struct entry_source {struct vcpu_gp_event *state;unsigned calls,fail,mismatch,reenter;};
static bool entry_read(void *ctx,uint32_t field,uint64_t *value){
 struct entry_source *source=ctx;
 const uint32_t fields[]={0x4016,0x4018,0x401a};
 const uint64_t values[]={0x80000b0d,0,0};
 assert(source->calls<3&&field==fields[source->calls]);
 *value=values[source->calls++];
 if(source->calls==source->mismatch)*value^=1;
 if(source->calls==source->reenter)assert(!vcpu_gp_entry(source->state,ctx,entry_read));
 return source->calls!=source->fail;
}
static void entry_tests(void){
 for(unsigned kind=0;kind<3;kind++)for(unsigned at=1;at<=3;at++){
  struct vcpu_gp_event state={.pending=true};struct entry_source source={.state=&state};
  if(kind==0)source.fail=at;else if(kind==1)source.mismatch=at;else source.reenter=at;
  assert(!vcpu_gp_entry(&state,&source,entry_read));
  assert(source.calls==at&&state.pending&&!state.busy&&state.failed==(kind==2));
  if(state.failed)assert(!vcpu_gp_entry(&state,&source,entry_read)&&source.calls==at);
 }
 struct vcpu_gp_event state={0};struct entry_source source={.state=&state};
 assert(vcpu_gp_entry(&state,0,0));state.pending=true;
 assert(!vcpu_gp_entry(&state,0,0)&&state.pending&&!state.failed);
 assert(vcpu_gp_entry(&state,&source,entry_read)&&source.calls==3&&state.pending&&!state.busy);
 assert(!vcpu_gp_entry(0,&source,entry_read));
}
int main(void){entry_tests();stage_tests();complete_tests();evidence_tests();puts("vCPU #GP event: isolated submission/completion, partial writes, reentry, pending retention and no replay PASS");}
