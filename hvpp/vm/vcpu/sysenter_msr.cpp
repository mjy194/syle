#include "sysenter_msr.h"
#include "msr_instruction.hpp"
using syle::msr_instruction;
static constexpr bool canonical(uint64_t x){return msr_instruction::canonical(x);}
static bool valid(uint32_t id,uint64_t x){return id==0x174?x<=65535:canonical(x);}
bool lse_apply(uint64_t g[15],uint64_t rip,unsigned cpl,uint64_t reason,
 unsigned length,uint32_t basic,uint32_t ext,void*r,bool(*read)(void*,uint32_t,uint64_t*),
 void*w,bool(*write)(void*,uint32_t,uint64_t)){
 if(!g||!read||!write||!(basic&(1u<<5))||!(ext&(1u<<29)))return false;
 const msr_instruction instruction(g[0],g[2],g[3],rip,cpl,reason,length);
 if(!instruction.valid())return false;
 uint32_t id=instruction.index();if(id<0x174||id>0x176)return false;
 uint32_t field=id==0x174?0x482a:id==0x175?0x6824:0x6826;uint64_t current;
 if(!read(r,field,&current)||!valid(id,current))return false;
 uint64_t value=instruction.writes()?instruction.value():current;
 if(!valid(id,value))return false;
 if(instruction.writes()&&!write(w,field,value))return false;
 if(!write(w,0x681e,instruction.next_rip()))return false;
 if(reason==31){g[0]=(uint32_t)value;g[3]=(uint32_t)(value>>32);}
 return true;
}
