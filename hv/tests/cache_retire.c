#include "../../hvpp/vm/vcpu/ext/cache.h"
#include <assert.h>
#include <stdio.h>
static struct fwb_state state;
static unsigned steps,fail,writes,reenter;
static uint32_t fields[3];static uint64_t values[3];
static bool sample(void *unused){(void)unused;return ++steps!=fail;}
static bool maintain(void *unused){(void)unused;assert(steps==1);return ++steps!=fail;}
static bool write_field(void *unused,uint32_t field,uint64_t value){
 (void)unused;assert(writes<3);fields[writes]=field;values[writes++]=value;steps++;
 if(writes==reenter)assert(!fwb_effect(&state,true,NULL,sample,maintain));
 return steps!=fail;
}
static void reset(void){state=(struct fwb_state){0};steps=fail=writes=reenter=0;}
static bool apply(const struct vmx_retirement *r){
 static const uint8_t bytes[]={0x0f,0x09};
 return fwb_apply_retire(&state,54,0,0x8000,2,0,bytes,2,r,true,true,NULL,sample,maintain,write_field);
}
int main(void){
 const struct vmx_retirement r={0x10202,9};
 for(unsigned f=0;f<=6;f++){
  reset();fail=f;assert(apply(&r)==!f);
  assert(steps==(f?f:6)&&!state.busy);
  if(!f){
   assert(fields[0]==0x6820&&values[0]==0x202);
   assert(fields[1]==0x4824&&values[1]==8);
   assert(fields[2]==0x681e&&values[2]==0x8002);
  }else{
   unsigned stopped=steps;fail=0;
   assert(state.failed&&!apply(&r)&&steps==stopped);
  }
 }
 for(unsigned at=1;at<=3;at++){
  reset();reenter=at;assert(!apply(&r)&&writes==at&&state.failed&&!state.busy);
 }
 const struct vmx_retirement invalid[]={{0,0},{0x102,0},{2,4},{0x202,3},{2,1},{2,16}};
 for(unsigned i=0;i<sizeof invalid/sizeof *invalid;i++){
  reset();assert(!apply(&invalid[i])&&!steps&&state.failed);
 }
 reset();assert(!apply(NULL)&&!steps&&state.failed);
 puts("strict cache retirement: sample/effect/RF/shadow/RIP order, NMI preservation, pre-effect rejection and failures PASS");
}
