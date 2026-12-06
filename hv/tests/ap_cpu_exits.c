#include "../mach_profile.h"
#include "../../hvpp/vm/ap_runtime.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../core/firmware_ap.h"
static struct firmware_ap_cpu firmware_ap;
#define execution firmware_ap.execution
static uint64_t flags,blocking,rsp;
static unsigned reads,writes,fail_read,fail_write;
static uint32_t fields[3];
static uint64_t values[3];
static bool rd(unsigned field,uint64_t *v){
 if(++reads==fail_read)return false;
 if(field==0x6820)*v=flags;
 else if(field==0x4824)*v=blocking;
 else {assert(field==0x681c);*v=rsp;}
 return true;
}
static bool wr(unsigned field,uint64_t value){
 assert(writes<3);fields[writes]=field;values[writes++]=value;
 return writes!=fail_write;
}
static bool de_mode_write(const struct cpu_control_state *s,enum fcm_register r,uint64_t v,struct cpu_control_state *next){
 *next=*s;
 if(r==FCM_CR0)next->cr0=v;
 else if(r==FCM_CR3)next->cr3=v;
 else next->cr4=v;
 return true;
}
static bool commit_vcpu_mode(struct cpu_control_state *s,const struct cpu_control_state *next){*s=*next;return true;}
static struct syle_ap_cpu_exit view(void){
 return syle_ap_cpu_exit_view(&firmware_ap,syle_mach_active_profile()->win_guest_policy,false,
  rd,wr,de_mode_write,commit_vcpu_mode);
}
static bool firmware_ap_cr_exit(uint64_t len,uint64_t q){
 const struct syle_ap_cpu_exit cpu=view();
 return syle_ap_cr_exit(&cpu,len,q);
}
static bool firmware_ap_halt_exit(uint64_t len){
 const struct syle_ap_cpu_exit cpu=view();
 return syle_ap_halt_exit(&cpu,len);
}
static unsigned tsc_writes;
static uint32_t tsc_fields[8];
static uint64_t tsc_values[8];
static bool tsc_rd(uint32_t field,uint64_t *v){
 if(field==0x4002){*v=(1u<<9)|(1u<<12);return true;}
 if(field==0x401e){*v=0;return true;}
 return false;
}
static bool tsc_wr(uint32_t field,uint64_t v){
 assert(tsc_writes<8);
 tsc_fields[tsc_writes]=field;tsc_values[tsc_writes++]=v;
 return true;
}
static void reset(void){
 memset(&firmware_ap,0,sizeof(firmware_ap));
 reads=writes=fail_read=fail_write=0;flags=0x202;blocking=0;rsp=0x4000;
 firmware_ap.last_rip=0x1000;firmware_ap.runnable=true;
}
int main(void){
 reset();execution.mode.cr3=0x9000;
 assert(firmware_ap_cr_exit(3,3|(1u<<4)|(4u<<8)));
 assert(writes==2&&fields[0]==0x681c&&values[0]==0x9000&&values[1]==0x1003);
 reset();assert(firmware_ap_cr_exit(3,3|(4u<<8))&&execution.mode.cr3==rsp);
 reset();fail_read=1;assert(!firmware_ap_cr_exit(3,3|(4u<<8))&&!writes);
 reset();assert(!firmware_ap_cr_exit(3,2)&&!writes);
 for(unsigned failure=1;failure<=2;failure++){
  reset();fail_read=failure;assert(!firmware_ap_halt_exit(1)&&firmware_ap.runnable&&!writes);
 }
 reset();blocking=3;assert(!firmware_ap_halt_exit(1)&&firmware_ap.runnable&&!writes);
 reset();blocking=1;fail_write=1;assert(!firmware_ap_halt_exit(1)&&firmware_ap.runnable);
 reset();blocking=1;assert(firmware_ap_halt_exit(1)&&!firmware_ap.runnable&&firmware_ap.halt_if);
 assert(writes==2&&fields[0]==0x4824&&values[0]==0&&fields[1]==0x681e&&values[1]==0x1001);
 reset();fail_write=1;assert(!firmware_ap_halt_exit(1));

 /* AP TSC update contracts: enable scaling, no-op on same sequence, fallback to exit. */
 reset();
 execution.mode.ia32e=true;
 struct syle_ap_tsc_update_cfg tcfg={
  .handoff=true,.cpu_count=36,.tsc_uncertain_ok=true,.parallel_invlpg_opt=true,
  .primary_caps=(UINT64_C(1)<<35),.secondary_caps=(UINT64_C(1)<<57),
  .vmx_multiplier=0x100000000ull,.vmx_offset=500,.tsc_origin=100,
  .verified_sequence=7,.verified_sequence_valid=true,.read_field=tsc_rd,.write_field=tsc_wr,
 };
 tsc_writes=0;
 assert(!syle_ap_tsc_update(NULL,&tcfg));
 assert(!syle_ap_tsc_update(&firmware_ap,NULL));
 assert(syle_ap_tsc_update(&firmware_ap,&tcfg));
 assert(firmware_ap.tsc_sequence==7 && tsc_writes==4 && tsc_fields[0]==0x2032 && tsc_values[0]==0x100000000ull);
 assert(tsc_fields[1]==0x2010 && tsc_values[1]==400 && tsc_fields[2]==0x4002 && !(tsc_values[2]&(1u<<9)) && tsc_fields[3]==0x401e);
 tsc_writes=0;
 assert(syle_ap_tsc_update(&firmware_ap,&tcfg) && tsc_writes==0);
 tcfg.verified_sequence_valid=false;
 assert(syle_ap_tsc_update(&firmware_ap,&tcfg) && firmware_ap.tsc_sequence==0 && tsc_writes==2);
 assert(tsc_fields[0]==0x4002 && (tsc_values[0]&(1u<<12)) && !(tsc_values[0]&(1u<<3)));
 assert(tsc_fields[1]==0x401e && !(tsc_values[1]&(1u<<25)));

 puts("AP CPU exits: CR/RSP access, HLT state, admission and commit failures PASS");
}
