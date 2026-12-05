#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
struct vmcs {uint64_t primary;bool readable;};
struct nested_l1_context {struct vmcs vmcs;struct {uint64_t reason,sec;} entry;};
static unsigned reads;
static bool fake_nvmx_peek(struct vmcs *v,uint32_t field,uint64_t *out){
 assert(field==0x4002);reads++;
 if(!v->readable)return false;
 *out=v->primary;return true;
}
#include "../../hvpp/hv/vmx/nested/vmx_nested_runtime.h"
static int nested_cache_intercept(struct nested_l1_context *ctx){
 uint64_t primary=0;
 bool ok=ctx->entry.reason==54?fake_nvmx_peek(&ctx->vmcs,0x4002,&primary):true;
 return vmx_nested_cache_intercept(ctx->entry.reason,ctx->entry.sec,ok,primary);
}
int main(void){
 struct nested_l1_context ctx={0};
 assert(nested_cache_intercept(&ctx)==0&&!reads);
 ctx.entry.reason=54;
 assert(nested_cache_intercept(&ctx)==-1&&reads==1);
 ctx.vmcs.readable=true;
 for(unsigned primary=0;primary<2;primary++)for(unsigned secondary=0;secondary<2;secondary++){
  ctx.vmcs.primary=primary?(UINT64_C(1)<<31):0;
  ctx.entry.sec=secondary?(UINT64_C(1)<<6):0;
  assert(nested_cache_intercept(&ctx)==(int)(primary&&secondary));
 }
 ctx.vmcs.primary=UINT32_MAX;ctx.entry.sec=UINT32_MAX;
 assert(nested_cache_intercept(&ctx)==1);
 ctx.entry.reason=54|(UINT64_C(1)<<31);unsigned before=reads;
 assert(nested_cache_intercept(&ctx)==0&&reads==before);
 puts("nested cache intercept: effective L1 secondary control, failed evidence and unrelated exits PASS");
}
