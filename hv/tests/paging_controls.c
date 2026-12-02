#include "../arch/x86/vmx/paging_controls.h"
#include <assert.h>
#include <stdio.h>
struct mock {unsigned calls,fail;uint64_t mask,primary,written_mask,written_primary;};
static bool read_field(void *ctx,uint32_t field,uint64_t *out){
 struct mock*m=ctx;assert(field==0x6002||field==0x4002);*out=field==0x6002?m->mask:m->primary;return ++m->calls!=m->fail;
}
static bool write_field(void *ctx,uint32_t field,uint64_t value){
 struct mock*m=ctx;if(field==0x6002)m->written_mask=value;else{assert(field==0x4002);m->written_primary=value;}
 return ++m->calls!=m->fail;
}
int main(void){
 const uint64_t native=(1u<<9)|(1u<<15)|(1u<<16),required=1u<<15;
 for(unsigned fail=1;fail<=4;fail++){
  struct mock m={.fail=fail,.mask=UINT64_MAX,.primary=UINT32_MAX};bool enabled=false;
  assert(!vmx_enable_paging(&enabled,0,0x80,required,native,&m,read_field,write_field));
  assert(!enabled&&m.calls==fail);
 }
 struct mock m={.mask=UINT64_MAX,.primary=UINT32_MAX};bool enabled=false,other=false;
 assert(vmx_enable_paging(&enabled,0x80,0x80,required,native,&m,read_field,write_field)&&!enabled&&!m.calls);
 assert(vmx_enable_paging(&enabled,0,0,required,native,&m,read_field,write_field)&&!enabled&&!m.calls);
 m.mask=0;assert(!vmx_enable_paging(&enabled,0,0x80,required,native,&m,read_field,write_field)&&m.calls==1);
 m.mask=UINT64_MAX;m.calls=0;
 assert(vmx_enable_paging(&enabled,0,0x80,required,native,&m,read_field,write_field));
 assert(enabled&&!other&&m.calls==4&&m.written_mask==(UINT64_MAX&~UINT64_C(0x80)));
 assert(m.written_primary==(UINT32_MAX&~(native&~required)));
 assert(vmx_enable_paging(&enabled,0,0x80,required,native,&m,read_field,write_field)&&m.calls==4);
 puts("VMX paging controls: capability no-op, required bits, read/write failures and committed enable flag PASS");
}
