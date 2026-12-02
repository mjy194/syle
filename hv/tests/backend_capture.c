#include "../linux_vcpu_backend.h"
#include <assert.h>
#include <stdio.h>
int main(void){
 struct lvb_context c={0};
 assert(!lvb_capture_idle(NULL)&&!lvb_capture_idle(&c));
 c.bound=true;assert(lvb_capture_idle(&c));
 c.root=0x1000;assert(!lvb_capture_idle(&c));
 c.active=true;assert(lvb_capture_idle(&c));
 c.current=0x2000;assert(!lvb_capture_idle(&c));
 c.active_vmcs.pages[0]=0x2000;
 c.current=0;assert(!lvb_capture_idle(&c));
 /* A noncurrent VMCS still prevents capture; all loaded pages must clear. */
 c.active_vmcs.pages[127]=0x3000;
 vmx_active_vmcs_clear(&c.active_vmcs,0x2000);
 assert(!lvb_capture_idle(&c));
 vmx_active_vmcs_clear(&c.active_vmcs,0x3000);
 assert(lvb_capture_idle(&c));
 c.root=0;assert(!lvb_capture_idle(&c));
 c.active=false;assert(lvb_capture_idle(&c));
 c.current=0x2000;assert(!lvb_capture_idle(&c));
 puts("native capture admission: fresh or retained idle CPU only, current/noncurrent VMCS and inconsistent ownership reject PASS");
}
