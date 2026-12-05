#include "../../hvpp/vm/ap_runtime.h"
#include "../core/firmware_vm.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static struct firmware_vm firmware_vm;
static struct firmware_ap_cpu firmware_ap;
static unsigned gp_calls,lapic_calls,failures;
static bool fail_gp,fail_lapic;
static bool safe(void){return true;}
static void fatal(void){abort();}
static void log_text(const char *s){(void)s;}
static void log_hex(uint64_t n){(void)n;}
static bool firmware_ap_failure(const char *s,bool current){(void)current;assert(s);++failures;return false;}
static bool firmware_ap_gp_complete(void){++gp_calls;assert(!lapic_calls);return !fail_gp;}
static bool linux_lapic_after(unsigned cpu,unsigned vector,uint64_t reason,uint64_t vectoring,bool entered){
 assert(cpu==2&&vector==32&&reason==48&&vectoring==0x80000020&&entered);
 ++lapic_calls;return !fail_lapic;
}
#ifdef SYLE_WINDOWS_GUEST
static bool win_sync_paging(struct cpu_control_state *state){(void)state;assert(lapic_calls);return true;}
#endif
#include "collect.inc"
static void reset(void){
 memset(&firmware_vm,0,sizeof firmware_vm);memset(&firmware_ap,0,sizeof firmware_ap);
 gp_calls=lapic_calls=failures=0;fail_gp=fail_lapic=false;
 firmware_vm.selected_ap=2;firmware_ap.page=0x2000;
 firmware_ap.execution.native.entry_status=1;
 firmware_ap.execution.exit=(struct vm_exit_info){.cpu_id=2,.vmcs=0x2000,.reason=48,.rip=0x1234,
  .qualification=0x81,.vectoring=0x80000020,.valid=CPU_EXIT_BASIC|CPU_EXIT_EVENTS|CPU_EXIT_QUALIFICATION};
 firmware_ap.last_reason=99;firmware_ap.last_qual=99;firmware_ap.last_rip=99;
}
int main(void){
 reset();firmware_ap.execution.gp.pending=true;
#ifdef SYLE_WINDOWS_GUEST
 firmware_ap.execution.native_paging=true;
#endif
 assert(firmware_ap_collect_exit(LVS_EXIT,32)&&!failures&&gp_calls==1&&lapic_calls==1);
 assert(firmware_ap.last_reason==48&&firmware_ap.last_qual==0x81&&firmware_ap.last_rip==0x1234);
 for(unsigned n=0;n<8;n++){
  reset();
  switch(n){
   case 0:firmware_ap.execution.exit.cpu_id=1;break;
   case 1:firmware_ap.execution.exit.vmcs=0x3000;break;
   case 2:firmware_ap.execution.exit.valid&=~CPU_EXIT_BASIC;break;
   case 3:firmware_ap.execution.exit.valid&=~CPU_EXIT_EVENTS;break;
   case 4:firmware_ap.execution.exit.valid&=~CPU_EXIT_QUALIFICATION;break;
   case 5:firmware_ap.execution.exit.reason=1u<<31;break;
   case 6:firmware_ap.execution.exit.reason=1u<<16;break;
   case 7:firmware_ap.execution.native.entry_status=0;break;
  }
  assert(!firmware_ap_collect_exit(LVS_EXIT,32)&&failures==1&&!gp_calls&&!lapic_calls);
  assert(firmware_ap.last_reason==99&&firmware_ap.last_qual==99&&firmware_ap.last_rip==99);
 }
 reset();fail_gp=true;firmware_ap.execution.gp.pending=true;
 assert(!firmware_ap_collect_exit(LVS_EXIT,32)&&gp_calls==1&&!lapic_calls);
 reset();fail_lapic=true;assert(!firmware_ap_collect_exit(LVS_EXIT,32)&&lapic_calls==1);
 reset();assert(!firmware_ap_collect_exit(LVS_BAD_STATE,32)&&!lapic_calls);
 puts("AP receipt: snapshot identity/validity, no VMREAD, ordered settlement and failures PASS");
}
