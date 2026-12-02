#include "../arch/x86/vmx/retire.h"
#include <assert.h>
#include <stdio.h>
static uint64_t vmcs[6];
static unsigned reads,read_fail;
static bool read_field(void *unused,uint32_t field,uint64_t *value){
 (void)unused;const uint32_t expected[]={0x6820,0x4824,0x6822,0x681a,0x4016,0x4408};
 assert(reads<6&&field==expected[reads]);
 *value=vmcs[reads++];return reads!=read_fail;
}
static void reset_capture(void){
 const uint64_t initial[]={0x10202,9,0,0x400,0,0x7fffffff};
 for(unsigned i=0;i<6;i++)vmcs[i]=initial[i];
 reads=read_fail=0;
}
int main(void){
 struct vmx_retirement captured;
 for(unsigned f=0;f<=6;f++){
  reset_capture();read_fail=f;captured=(struct vmx_retirement){77,88};
  assert(vmx_capture_quiet_retirement(&captured,NULL,read_field)==!f);
  if(f)assert(captured.flags==77&&captured.blocking==88&&reads==f);
  else assert(captured.flags==0x10202&&captured.blocking==9&&reads==6);
 }
 const struct {unsigned field;uint64_t value;} bad[]={
  {0,0},{0,0x10302},{1,3},{1,4},{2,1},{3,0},{4,1},
  {5,0x80000000},{5,UINT64_C(1)<<32}
 };
 for(unsigned i=0;i<sizeof bad/sizeof *bad;i++){
  reset_capture();vmcs[bad[i].field]=bad[i].value;captured=(struct vmx_retirement){77,88};
  assert(!vmx_capture_quiet_retirement(&captured,NULL,read_field));
  assert(captured.flags==77&&captured.blocking==88);
 }
 reset_capture();assert(!vmx_capture_quiet_retirement(NULL,NULL,read_field)&&!reads);
 assert(!vmx_capture_quiet_retirement(&captured,NULL,NULL)&&!reads);
 puts("VMX quiet retirement capture: independent header, read failures, debug/event admission and atomic publication PASS");
}
