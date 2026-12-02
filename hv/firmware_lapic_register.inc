/* The caller has sampled this vCPU's timer before changing registers. */
static bool firmware_lapic_register(struct guest_apic *apic,uint32_t off,bool write,
 uint32_t *value,uint64_t now,struct guest_apic_effect *effect){
 if(write&&!(apic->irq.svr&0x100)&&(off==0x2f0||(off>=0x320&&off<=0x370)))
  *value|=1u<<16;
 if(write&&off==0xf0){
  if(*value&~0x3ffu)return false;
  if(!(*value&0x100)){
   for(unsigned i=0;i<6;i++)apic->lvt[i]|=1u<<16;
   apic->timer.lvt|=1u<<16;
  }
  apic->irq.svr=*value|15;
 }else if(write&&(off==0x350||off==0x360||off==0x370)&&!(*value&~(off==0x370?0x110ffu:0x1f7ffu))){
  /* Delivery status and LINT remote IRR are read-only even on RMW writes. */
  apic->lvt[off==0x350?3:off==0x360?4:5]=*value&~0x5000u;
 }else if(write&&(off==0x330||off==0x340||off==0x2f0)){
  if(*value&~0x117ffu)return false;
  apic->lvt[off==0x2f0?0:off==0x330?1:2]=*value&~0x1000u;
 }else if(write&&off==0x3e0&&*value==apic->timer.divide){
  /* Re-selecting the current divisor preserves the running countdown. */
 }else if(!guest_apic_mmio(apic,off,4,write,value,now,effect))return false;
 return true;
}
