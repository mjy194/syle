#include "../core/firmware_vcpu.h"
#include <assert.h>
#include <stdio.h>
static struct firmware_vcpu_execution a,b;
int main(void){
 assert(firmware_vcpu_events_idle(&a));
 bool *flags[]={&a.gp.pending,&a.gp.failed,&a.gp.busy,&a.debug_pf.pending,
  &a.debug_pf.failed,&a.debug_pf.busy,&a.event_commit.failed,&a.event_commit.busy};
 for(unsigned mask=0;mask<256;mask++){
  for(unsigned i=0;i<8;i++)*flags[i]=(mask&(1u<<i))!=0;
  assert(firmware_vcpu_events_idle(&a)==(mask==0));
  assert(firmware_vcpu_events_idle(&b));
 }
 a=(struct firmware_vcpu_execution){0};
 for(unsigned vector=1;vector<256;vector++){
  a.event_commit.vector=vector;
  assert(!firmware_vcpu_events_idle(&a)&&firmware_vcpu_events_idle(&b));
 }
 a.event_commit.vector=0;a.lapic.nmi_pending=true;
 assert(firmware_vcpu_events_idle(&a));
 a.debug_pf.armed=true;a.debug_pf.error=5;
 assert(firmware_vcpu_events_idle(&a));
 for(unsigned mask=0;mask<8;mask++){
  a=(struct firmware_vcpu_execution){0};
  a.gp.pending=(mask&1)!=0;a.debug_pf.pending=(mask&2)!=0;a.event_commit.vector=(mask&4)?2:0;
  unsigned owners=(mask&1)+((mask>>1)&1)+((mask>>2)&1);
  assert(firmware_vcpu_local_events_valid(&a)==(owners<=1));
  assert(firmware_vcpu_local_events_valid(&b));
 }
 a=(struct firmware_vcpu_execution){0};
 bool *failed[]={&a.gp.failed,&a.gp.busy,&a.debug_pf.failed,&a.debug_pf.busy,&a.event_commit.failed,&a.event_commit.busy};
 for(unsigned i=0;i<6;i++){
  *failed[i]=true;assert(!firmware_vcpu_local_events_valid(&a));*failed[i]=false;
 }
 for(unsigned vector=0;vector<=256;vector++){
  a.event_commit.vector=vector;
  assert(firmware_vcpu_local_events_valid(&a)==(vector==0||vector==2||(vector>=16&&vector<=255)));
 }
 puts("entry ownership: GP/PF/IRQ/NMI receipts block register bursts, idle instrumentation and unreserved NMI do not, vCPU isolation PASS");
}
