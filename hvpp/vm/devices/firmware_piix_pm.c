#include "../../hv/hw_field.h"
#include "../../../hv/arch/x86/vmx/io_instruction.h"
#include "firmware_piix_pm.h"
#include "../../../hv/firmware_cpuhp_absent.h"
#include "../../../hv/firmware_port92.h"
static bool canonical(uint64_t x){return (x>>47)==0||(x>>47)==0x1ffff;}
bool fpp_init_features(struct fpp_state*s,uint64_t e,uint64_t r,uint64_t gap,const struct fpp_features*f){
 if(!s||s->failed||s->pm.ready||!f)return false;
 if(!fpm_init_features(&s->pm,e,r,gap,&f->pm))return false;
 s->pci.address=0;s->absent_dword_port=f->absent_dword_port;return true;
}
bool fpp_init(struct fpp_state*s,uint64_t e,uint64_t r,uint64_t gap){
 const struct fpp_features features={0};return fpp_init_features(s,e,r,gap,&features);
}
static bool access(struct fpp_state*s,uint64_t q,uint64_t*rax,uint64_t epoch,uint64_t ref){
 unsigned size=q&7,w=size==0?1:size==1?2:size==3?4:0,port=(q>>16)&0xffff;
 bool input=!!(q&8);
 if(!w)return false;
 if(s->absent_dword_port&&port==s->absent_dword_port&&input&&w==4){*rax=UINT32_MAX;return true;}
 if(port==0x92)return fp92_io((uint16_t)port,w,input,rax);
 if(port==0xaf00||port==0xaf05)return fcha_io((uint16_t)port,w,input,rax);
 if((s->pm.features.sci_control&&port==0xb004)||
    (s->pm.features.timer_irq&&port>=0xb000&&port<0xb004)){
  uint32_t value=(uint16_t)*rax;
  if(!fpm_io(&s->pm,epoch,ref,port,w,input,&value))return false;
  if(input){uint64_t mask=w==1?0xff:0xffff;*rax=(*rax&~mask)|value;}
  return true;
 }
 if(port==0xb008){uint32_t value=(uint32_t)*rax;if(!fpm_io(&s->pm,epoch,ref,port,w,input,&value))return false;*rax=value;return true;}
 uint32_t address=s->pci.address;
 if(port>=0xcfc&&port<=0xcff&&(address&0x80000000)&&(address&0x00ffff00)==0x00000b00){
  if((port&(w-1))||w>0xd00-port)return false;
  unsigned off=(address&0xfc)+(port-0xcfc);uint32_t value=(uint32_t)*rax;
  if(w<4)value&=(1u<<(w*8))-1;
  if(!fpm_config(&s->pm,off,w,!input,&value))return false;
  if(input){uint64_t mask=w==4?UINT64_C(0xffffffff):(UINT64_C(1)<<(w*8))-1;*rax=w==4?value:(*rax&~mask)|value;}
  return true;
 }
 return fpi_exit(&s->pci,q,rax);
}
bool fpp_io(struct fpp_state*s,uint64_t g[15],uint64_t rip,unsigned cpl,uint64_t q,unsigned len,uint64_t epoch,uint64_t ref,const uint8_t*instruction,unsigned available,bool exclusive,void*ctx,bool(*wr)(void*,uint32_t,uint64_t)){
 if(!s)return false;
 if(s->busy){s->failed=true;return false;}
 if(s->failed||!exclusive)return false;
 if(!fpm_sample(&s->pm,epoch,ref)){s->failed=true;return false;}
 if(!vmx_scalar_io_encoding(q,len,instruction,available)||!g||!wr||cpl||(q&~UINT64_C(0xffff004b))||!canonical(rip)||rip>UINT64_MAX-len||!canonical(rip+len)||
 ((q&64)?(len!=((q&7)==1?3u:2u)||((q>>16)&0xffff)>255):(len!=((q&7)==1?2u:1u)||(uint16_t)g[3]!=(uint16_t)(q>>16)))){s->failed=true;return false;}
 struct fpp_state next=*s;uint64_t value=g[0];
 if(!access(&next,q,&value,epoch,ref)){s->failed=true;return false;}
 s->busy=true;
 if(!wr(ctx,syle_hw_field_id(SYLE_HW_GUEST_RIP),rip+len)||s->failed||!s->busy){s->failed=true;s->busy=false;return false;}
 *s=next;g[0]=value;return true;
}
