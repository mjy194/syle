#include "../core/firmware_vcpu.h"
#include <assert.h>
#include <stdio.h>
static struct firmware_vcpu_execution cpu;
static struct pic_master_04 pic;
static bool read_field(void *ctx,uint32_t field,uint64_t *value){(void)ctx;assert(field==0x4002);*value=0x80000000;return true;}
static bool write_field(void *ctx,uint32_t field,uint64_t value){(void)ctx;(void)field;(void)value;return true;}
static void port(unsigned number,uint8_t value){assert(pm04_access(&pic,number,true,&value,true));}
static void init(bool irq){
 cpu=(struct firmware_vcpu_execution){0};cpu.legacy_pic.active=true;
 assert(pm04_init(&pic,9,0,false));port(32,17);port(33,48);port(33,4);port(33,1);port(33,0xea);
 if(irq)assert(pm04_level4(&pic,9,true));
 assert(lpr_init(&cpu.legacy_pic.runtime,&pic,UINT64_C(4)<<32));
}
int main(void){
 struct lei_snapshot guest={.rflags=0x202};
 init(false);
 assert(lpr_before(&cpu.legacy_pic.runtime,&pic,&guest,0,read_field,write_field));
 assert(cpu.legacy_pic.runtime.inflight&&cpu.legacy_pic.runtime.irq.event.phase==LEI_IDLE);
 cpu.gp.pending=true;assert(firmware_vcpu_entry_events_valid(&cpu));
 init(true);guest.high_pending=true;guest.entry_info=0x80000b0d;cpu.gp.pending=true;
 assert(lpr_before(&cpu.legacy_pic.runtime,&pic,&guest,0,read_field,write_field));
 assert(cpu.legacy_pic.runtime.irq.event.phase==LEI_IDLE&&firmware_vcpu_entry_events_valid(&cpu));
 guest.high_pending=false;guest.entry_info=0;
 init(true);guest.rflags=2;
 assert(lpr_before(&cpu.legacy_pic.runtime,&pic,&guest,0,read_field,write_field));
 assert(cpu.legacy_pic.runtime.inflight&&cpu.legacy_pic.runtime.irq.event.phase==LEI_IDLE);
 assert(firmware_vcpu_entry_events_valid(&cpu));
 init(true);guest.rflags=0x202;
 assert(lpr_before(&cpu.legacy_pic.runtime,&pic,&guest,0,read_field,write_field));
 assert(cpu.legacy_pic.runtime.irq.event.phase==LEI_STAGED&&firmware_vcpu_entry_events_valid(&cpu));
 struct firmware_vcpu_execution saved=cpu;
 for(unsigned condition=0;condition<12;condition++){
  cpu=saved;
  switch(condition){
   case 0:cpu.gp.pending=true;break;
   case 1:cpu.debug_pf.pending=true;break;
   case 2:cpu.event_commit.vector=2;break;
   case 3:cpu.legacy_pic.runtime.irq.event.armed=false;break;
   case 4:cpu.legacy_pic.runtime.irq.event.cancellable=true;break;
   case 5:cpu.legacy_pic.runtime.irq.event.cleaned=true;break;
   case 6:cpu.legacy_pic.runtime.irq.ticket.serial++;break;
   case 7:cpu.legacy_pic.runtime.irq.ticket.vector++;break;
   case 8:cpu.legacy_pic.runtime.inflight=false;break;
   case 9:cpu.legacy_pic.runtime.irq.event.phase=LEI_DELIVERED;break;
   case 10:cpu.legacy_pic.runtime.irq.event.phase=LEI_QUARANTINED;break;
   case 11:cpu.legacy_pic.runtime.failed=true;break;
  }
  assert(!firmware_vcpu_entry_events_valid(&cpu));
 }
 cpu=saved;
 assert(lpr_after(&cpu.legacy_pic.runtime,&pic,PMG_EXIT,30,0,0,write_field));
 assert(firmware_vcpu_entry_events_valid(&cpu)&&!cpu.legacy_pic.runtime.inflight);
 puts("PIC entry ownership: real empty/deferred/staged receipts, conflicts, ticket consistency and settled delivery PASS");
}
