#include "../../hvpp/vm/vcpu/ext/cache.h"
#include "../arch/x86/vmx/retire.h"
#include <assert.h>
#include <stdio.h>
struct nested_l1_context {struct fwb_state cache;};
static struct nested_l1_context cpu;
static unsigned effects,writes,events,step,fail,reenter;
static uint32_t fields[3];static uint64_t values[3];
static bool nested_cache_complete(struct nested_l1_context*,uint64_t,uint64_t,uint64_t,bool);
static bool effect(void){
 effects++;step++;
 if(reenter)assert(!nested_cache_complete(&cpu,0x8002,0x10002,0,true));
 return step!=fail;
}
static bool guest_cache_barrier(void *unused){(void)unused;return effect();}
static bool cache_maintain(void *ctx){bool *attempted=ctx;assert(!*attempted);*attempted=true;return effect();}
static bool wr(uint32_t field,uint64_t value){
 assert(writes<3);fields[writes]=field;values[writes++]=value;return ++step!=fail;
}
static bool pic_write(void *unused,uint32_t f,uint64_t v){(void)unused;return wr(f,v);}
static bool nested_reentry_event(struct nested_l1_context *c){assert(c==&cpu);events++;return ++step!=fail;}
#include "../../hvpp/hv/vmx/nested/vmx_nested_runtime.h"
static bool ncc_maintain(void *c,bool *attempted){(void)c;return cache_maintain(attempted);}
static bool ncc_reentry(void *c){return nested_reentry_event((struct nested_l1_context*)c);}
static bool nested_cache_complete(struct nested_l1_context *ctx,uint64_t next,uint64_t flags,uint64_t blocking,bool ordering_only){
 struct vmx_nested_cache_io io={ctx,guest_cache_barrier,ncc_maintain,pic_write,ncc_reentry};
 return vmx_nested_cache_complete(&ctx->cache.failed,&ctx->cache.busy,next,flags,blocking,ordering_only,&io);
}
static void reset(void){cpu=(struct nested_l1_context){0};effects=writes=events=step=fail=reenter=0;}
int main(void){
 for(unsigned ordering=0;ordering<2;ordering++){
  unsigned phases=ordering?4:3;
  reset();assert(nested_cache_complete(&cpu,0x8002,0x10002,0,ordering));
  assert(effects==1&&writes==2&&events==ordering&&!cpu.cache.failed&&!cpu.cache.busy);
  assert(fields[0]==(ordering?0x6820u:0x681eu)&&values[0]==(ordering?2u:0x8002u));
  assert(fields[1]==(ordering?0x681eu:0x4016u)&&values[1]==(ordering?0x8002u:0u));
  for(unsigned f=1;f<=phases;f++){
   reset();fail=f;assert(!nested_cache_complete(&cpu,0x8002,0x10002,0,ordering));
   assert(cpu.cache.failed&&!cpu.cache.busy&&step==f&&effects==1);
   unsigned stopped=step;fail=0;
   assert(!nested_cache_complete(&cpu,0x8002,0x10002,0,ordering)&&step==stopped);
  }
  reset();reenter=1;assert(!nested_cache_complete(&cpu,0x8002,0x10002,0,ordering));
  assert(cpu.cache.failed&&!cpu.cache.busy&&effects==1&&!writes&&!events);
 }
 /* Retire RF and interrupt shadow before RIP, retaining NMI blocking. */
 for(unsigned f=0;f<=5;f++){
  reset();fail=f;
  bool ok=nested_cache_complete(&cpu,0x8002,0x10202,9,true);
  assert(ok==!f&&step==(f?f:5));
  if(!f){
   assert(writes==3&&fields[0]==0x6820&&values[0]==0x202);
   assert(fields[1]==0x4824&&values[1]==8);
   assert(fields[2]==0x681e&&values[2]==0x8002&&events==1);
  }else assert(cpu.cache.failed&&!cpu.cache.busy);
 }
 reset();assert(!fwb_effect(&cpu.cache,false,NULL,NULL,NULL)&&!cpu.cache.failed);
 assert(!fwb_effect(&cpu.cache,true,NULL,NULL,NULL)&&cpu.cache.failed);
 puts("nested cache commit: maintenance/order barrier, RIP/flags/event failure retention and recursive rejection PASS");
}
