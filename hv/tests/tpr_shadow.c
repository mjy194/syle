#include "../../hvpp/hv/vmx/tpr_shadow.h"
#include "../arch/x86/vmx/tpr_shadow.h"
#include <assert.h>
#include <stdio.h>
static bool success;
static unsigned calls;
static int free_page(uint64_t page){assert(page==4096);calls++;return success;}
struct binding {unsigned step,fail,allocations,writes;uint64_t fields[3];uint8_t bytes[4096];};
static bool advance(struct binding *b){return ++b->step!=b->fail;}
static uint64_t allocate(void *ctx){struct binding*b=ctx;b->allocations++;return advance(b)?4096:0;}
static uint8_t *map(void *ctx,uint64_t page){assert(page==4096);struct binding*b=ctx;return advance(b)?b->bytes:0;}
static bool read_control(void *ctx,uint32_t field,uint64_t *out){assert(field==0x4002);*out=UINT64_C(3)<<19;return advance(ctx);}
static bool write_control(void *ctx,uint32_t field,uint64_t value){
 struct binding*b=ctx;const uint32_t fields[]={0x2012,0x401c,0x4002};
 assert(b->writes<3&&field==fields[b->writes]);b->fields[b->writes++]=value;
 return advance(b); /* Failure may follow a hardware-visible write. */
}
static void bind_tests(void){
 for(unsigned failure=1;failure<=6;failure++){
  struct binding b={.fail=failure};struct vcpu_tpr_shadow t={0};
  struct vmx_tpr_ops ops={&b,allocate,map,read_control,write_control};
  assert(!vmx_tpr_bind(&t,UINT64_C(1)<<53,0x70,&ops)&&b.step==failure);
  assert(t.page==(failure>2?4096u:0u)&&!t.value);
 }
 struct binding b={0};struct vcpu_tpr_shadow t={0};
 struct vmx_tpr_ops ops={&b,allocate,map,read_control,write_control};
 assert(vmx_tpr_bind(&t,0,0x70,&ops)&&!b.step);
 assert(vmx_tpr_bind(&t,(UINT64_C(1)<<53)|(1u<<19),0x70,&ops)&&!b.step);
 assert(vmx_tpr_bind(&t,UINT64_C(1)<<53,0x70,&ops));
 assert(t.page==4096&&t.value==b.bytes+0x80&&*t.value==0x70&&!t.threshold);
 assert(b.fields[0]==4096&&!b.fields[1]&&b.fields[2]==(1u<<21));
 for(unsigned i=0;i<4096;i++)assert(b.bytes[i]==(i==0x80?0x70:0));
 b.writes=0;t.threshold=8;
 assert(vmx_tpr_bind(&t,UINT64_C(1)<<53,0x40,&ops));
 assert(b.allocations==1&&*t.value==0x40&&!t.threshold);
}
int main(void){
 bind_tests();
 uint8_t priority=0x80;
 struct vcpu_tpr_shadow first={4096,&priority,5},second={8192,0,3};
 assert(!vcpu_tpr_release(&first,free_page));
 assert(first.page==4096&&first.value==&priority&&first.threshold==5);
 assert(second.page==8192&&second.threshold==3);
 success=true;assert(vcpu_tpr_release(&first,free_page));
 assert(!first.page&&!first.value&&!first.threshold&&calls==2);
 assert(vcpu_tpr_release(&first,free_page)&&calls==2);
 puts("TPR shadow: failed free retains ownership, successful release revokes view, independent records and idempotence PASS");
}
