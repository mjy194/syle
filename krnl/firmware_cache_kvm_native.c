/* NONDEFAULT: must only be linked into the separately admitted KVM fixture.
 * This instruction executes in Syle's outer guest, never in the user's OS.
 * Runtime identification is an accident-prevention gate, not a replacement
 * for verifying outer VMCS01 interception and the fixed QEMU device graph.
 * No default target links this file. No OS settings are modified here. */
#include <stdbool.h>
#include <stdint.h>
#ifndef SYLE_CACHE_KVM_FIXTURE
#error "Only compile after scoped KVM fixture admission"
#endif
static void cpuid(uint32_t leaf,uint32_t*a,uint32_t*b,uint32_t*c,uint32_t*d){
 __asm__ volatile("cpuid":"=a"(*a),"=b"(*b),"=c"(*c),"=d"(*d):"a"(leaf),"c"(0):"memory");
}
bool fwb_kvm_environment(void){
 uint32_t a,b,c,d;uint16_t cs;uint64_t flags;
 __asm__ volatile("mov %%cs,%0":"=r"(cs));__asm__ volatile("pushfq; pop %0":"=r"(flags));
 if((cs&3)||(flags&512))return false;
 cpuid(1,&a,&b,&c,&d);if(!(c&(1u<<31)))return false;
 /* QEMU/KVM with Hv leaves uses 0x40000100; without Hv leaves it uses 0x40000000. */
 cpuid(0x40000100,&a,&b,&c,&d);
 if(a>=0x40000101&&a<0x40000200&&b==0x4b4d564b&&c==0x564b4d56&&d==0x4d)return true;
 cpuid(0x40000000,&a,&b,&c,&d);
 return a>=0x40000001&&a<0x40000100&&b==0x4b4d564b&&c==0x564b4d56&&d==0x4d;
}
bool fwb_cache_allowed(void){
 uint32_t a,b,c,d;uint16_t cs;uint64_t flags;
 __asm__ volatile("mov %%cs,%0":"=r"(cs));__asm__ volatile("pushfq; pop %0":"=r"(flags));
 if((cs&3)||(flags&512))return false;
 cpuid(1,&a,&b,&c,&d);
 if(!(c&(1u<<31)))return true; /* Bare-metal CPL0 with IF=0. */
 return fwb_kvm_environment();
}
bool fwb_kvm_maintain(void){
 if(!fwb_cache_allowed())return false;
 /* x86-64 CPL0 WBINVD has no memory operand and no optional CPUID feature.
  * In nested KVM the outer KVM owns its physical effect; on bare metal CPL0
  * executes native cache maintenance directly. */
 __asm__ volatile("mfence; wbinvd; mfence":::"memory");
 return true;
}
