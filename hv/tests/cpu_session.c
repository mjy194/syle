#include "../core/firmware_cpu.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct firmware_cpu_session session,before;
int main(void){
 assert(!firmware_cpu_reset_closed(NULL));
 for(unsigned cause=0;cause<11;cause++){
  session=(struct firmware_cpu_session){0};
  session.backend.bound=true;session.control.cr4=0x620;
  switch(cause){
  case 0:session.control.vmxe_changed=true;break;
  case 1:session.backend.active=true;break;
  case 2:session.backend.root=0x1000;break;
  case 3:session.backend.current=0x2000;break;
  case 4:session.backend.active_vmcs.pages[127]=0x3000;break;
  case 5:session.host.cpu.active=true;break;
  case 6:session.host.cpu.page=0x1000;break;
  case 7:session.host.vmcs.page=0x2000;break;
  case 8:session.host.ready=true;break;
  case 9:session.host.quarantined=true;break;
  case 10:session.backend.active_vmcs.pages[0]=0x4000;break;
  }
  before=session;
  assert(!firmware_cpu_reset_closed(&session));
  assert(!memcmp(&session,&before,sizeof session));
 }
 session=(struct firmware_cpu_session){0};
 session.backend.bound=true;session.control.cr4=0x620;
 session.host.vmcs.detached=true;session.host.open_stage=10;
 session.ops.context=&session.backend;session.host.owner.context=&session.backend;
 assert(firmware_cpu_reset_closed(&session));
 before=(struct firmware_cpu_session){0};
 assert(!memcmp(&session,&before,sizeof session));
 assert(firmware_cpu_reset_closed(&session));
 puts("CPU session reset: retained ownership rejects without mutation; fully closed reset and repetition PASS");
}
