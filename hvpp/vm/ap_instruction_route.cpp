#include "ap_instruction_route.h"
#include "../../hv/firmware_cpu_mode.h"

bool syle_route_ap_instruction(const struct syle_ap_instruction_route *o,const char **step){
 if(o->reason==52)return o->timer();
 if(o->reason==48)return o->mmio();
 if(o->reason==0&&o->debug_pf)return o->debug_pf();
 uint64_t length;
 if(!o->read(0x440c,&length)){*step="dispatch.read_length";return false;}
 if(!length||length>15){*step="dispatch.invalid_length";return false;}
 auto instruction=o->instruction(length);
 const auto index=static_cast<uint32_t>(o->gpr[2]);
 switch(o->reason){
 case 10:return cpu_instruction_cpuid(&instruction,o->io,o->cpuid);
 case 12:return o->halt(length);
 case 14:return o->handoff&&o->ia32e&&o->invlpg(o->gpr,o->rip,o->qualification,length,o->scaled_tsc);
 case 15:if(o->rdpmc)return o->rdpmc(length);break;
 case 16:return o->tsc_handles(o->reason,index)&&o->tsc(&instruction);
 case 28:return o->cr(length,o->qualification);
 case 29:return o->dr(length,o->qualification);
 case 30:if(o->handoff)return o->pio(&instruction);break;
 case 31:case 32:
  if(o->nested_enabled&&o->reason==31&&o->nested_msr(o->gpr[2]))return o->nested(&instruction);
  if(o->tsc_handles(o->reason,index))return o->tsc(&instruction);
  return o->msr(&instruction);
 case 40:return o->pause(length);
 case 54:return o->cache(length,o->qualification);
 case 55:
  if(o->xcr0_write){
   uint64_t flags;
   if(length!=3||!(o->cr4&FCM_OSXSAVE)||!o->read(0x6820,&flags))return false;
   const uint64_t value=(uint64_t(static_cast<uint32_t>(o->gpr[3]))<<32)|static_cast<uint32_t>(o->gpr[0]);
   if(!o->xcr0_write(o->xcr0,index,value))return o->gp();
   return (!(flags&0x10000)||o->write(0x6820,flags&~UINT64_C(0x10000)))&&o->write(0x681e,o->rip+length);
  }
  break;
 default:
  if(o->nested_enabled&&((o->reason>=19&&o->reason<=27)||o->reason==50||o->reason==53))
   return o->nested(&instruction);
  break;
 }
 *step="dispatch.unhandled_exit";return false;
}
