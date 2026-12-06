#include "entry_adapters.h"
extern "C" {
#include "../../hv/core/firmware_interrupts.h"
#include "vcpu/lapic_transfer.h"
}
int syle_l2_interrupt(struct guest_apic *apic, struct lvn_context *cpu, unsigned id, const struct syle_l2_event_ops *ops, uint32_t pin, uint64_t block,
                                   uint64_t rflags,uint64_t *entry_event,
                                   bool *halted,bool *want_window){
 *want_window=false;
 ops->pmu(cpu,apic);
 uint64_t now;
 if(!ops->poll(id,&now))return -1;
 if(apic->nmi_pending&&!(pin&8)){
  if(guest_apic_nmi_ready(block,*entry_event)){
   *entry_event=UINT32_C(0x80000202);
   *halted=false;
   return 1;
  }
 }
 if(pin&1)return 0;
 uint8_t vector=0;
 bool pending=guest_apic_select(apic,&vector);
 if(*halted){
  if(!pending||!(rflags&0x200))return 2;
  *halted=false;
 }
 if(!pending)return 0;
 if(!(*entry_event&(1u<<31))&&(rflags&0x200)&&!(block&3)){
  *entry_event=0x80000000u|vector;
  return 1;
 }
 if(!(rflags&0x200)||(block&3))*want_window=true;
 return 0;
}
/* The selected event remains pending until the VMCS02 write succeeds. */
bool syle_l2_stage(struct guest_apic *apic, struct firmware_interrupt_runtime *receipts, unsigned id,uint64_t event,syle_entry_write write){
 if(!nested_lapic_transfer(apic,event,nullptr,write))return false;
 if(!id&&(event&0x700)==0){receipts->staged++;receipts->accepted++;}
 return true;
}
