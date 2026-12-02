#include "../include/syle/host_smp_boot.h"
#include "../include/syle/host_memory.h"
#include "smp_boot_platform.inc"

static void write_msr(unsigned n,uint64_t v){
 __asm__ volatile("wrmsr"::"c"(n),"a"((uint32_t)v),"d"((uint32_t)(v>>32)):"memory");
}
uint32_t host_apic_id(const struct host_apic *apic){
 return apic->x2apic?(uint32_t)msr(0x802):(apic->registers[0x20/4]>>24);
}
void host_apic_eoi(const struct host_apic *apic){
 if(apic->x2apic)write_msr(0x80b,0);
 else apic->registers[0xb0/4]=0;
}
void host_apic_init_local(const struct host_apic *apic){
 if(apic->x2apic){
  uint64_t base=msr(0x1b);
  if(!(base&(1u<<10)))write_msr(0x1b,base|(1u<<10)|(1u<<11));
  write_msr(0x808,0);
  write_msr(0x80f,(msr(0x80f)&~UINT64_C(0x1ff))|0x1ff);
 }else{
  apic->registers[0x80/4]=0;
  apic->registers[0xf0/4]=(apic->registers[0xf0/4]&~UINT32_C(0x1ff))|0x1ff;
 }
}
bool host_apic_send(const struct host_apic *apic,uint32_t target,uint32_t command){
 if(apic->x2apic){
  __asm__ volatile("mfence":::"memory");
  write_msr(0x830,((uint64_t)target<<32)|command);
  return true;
 }
 return icr(apic->registers,target,command);
}

uint64_t host_apic_base(void){return msr(0x1b);}
uint32_t host_apic_boot_id(bool x2apic){return x2apic?(uint32_t)msr(0x802):cpu_id();}
bool host_smp_boot_delay(unsigned ticks){return delay(ticks);}
bool host_smp_boot_read(void *boot,uint64_t physical,void *destination,size_t bytes){
 return read_physical(boot,physical,destination,bytes);
}
bool host_smp_trampoline_owned(const struct syle_boot_info *boot){return low_owned(boot);}
