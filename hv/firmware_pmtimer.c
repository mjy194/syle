#include "firmware_pmtimer.h"
bool fpm_init_features(struct fpm_state*s,uint64_t e,uint64_t r,uint64_t gap,const struct fpm_features*f){
 if(!s||s->ready||s->failed||!e||!gap||!f||f->s5_type>7||
    ((f->timer_irq||f->s5)&&!f->sci_control))return false;
 *s=(struct fpm_state){.origin=r,.last=r,.epoch=e,.max_gap=gap,.pmba=1,.ready=true,.features=*f};return true;
}
bool fpm_init(struct fpm_state*s,uint64_t e,uint64_t r,uint64_t gap){
 const struct fpm_features features={0};return fpm_init_features(s,e,r,gap,&features);
}
bool fpm_sample(struct fpm_state*s,uint64_t e,uint64_t r){
 if(!s||!s->ready||s->failed)return false;
 if(e!=s->epoch||r<s->last||r<s->origin||r-s->last>s->max_gap){s->failed=true;return false;}
 uint64_t elapsed=r-s->origin;
 /* Since 3579545<10000000, full result <= elapsed and cannot overflow. */
 uint64_t ticks=(elapsed/10000000)*UINT64_C(3579545)+(elapsed%10000000)*UINT64_C(3579545)/10000000;
 if((ticks>>23)!=(s->ticks>>23))s->timer_status=true;
 s->ticks=ticks;s->last=r;return true;
}
bool fpm_config(struct fpm_state*s,unsigned off,unsigned width,bool write,uint32_t*v){
 if(!s||!s->ready||s->failed||!v)return false;
 if(off==0x40&&width==4){
  if(write){if(*v!=1&&*v!=0xb001)return false;if(s->enable&&*v!=s->pmba)return false;s->pmba=*v;}
  else *v=s->pmba;
  return true;
 }
 if(off==0x80&&width==1){
  if(write){if(*v>1||(*v&&s->pmba!=0xb001))return false;s->enable=(uint8_t)*v;}
  else *v=s->enable;
  return true;
 }
 return false;
}
bool fpm_io(struct fpm_state*s,uint64_t e,uint64_t r,unsigned port,unsigned width,bool input,uint32_t*v){
 if(!s||!s->ready||s->failed||!v||!s->enable||s->pmba!=0xb001)return false;
 if(s->features.timer_irq&&port>=0xb000&&port<0xb004){
  if((width!=1&&width!=2)||(width==2&&(port&1))||!fpm_sample(s,e,r))return false;
  bool status=port<0xb002;
  if(input)*v=(port&1)?0:(status?s->timer_status:s->timer_irq_enabled);
  else if(!(port&1)){
   if(status){if(*v&1)s->timer_status=false;}
   else s->timer_irq_enabled=(*v&1)!=0;
  }
  return true;
 }
 if(s->features.sci_control&&port==0xb004){
  if(width!=2)return false;
  if(!input&&s->features.s5&&(*v&0x2000u)&&
     ((*v>>10)&7)==s->features.s5_type&&!(*v&~0x3c01u)){
   if(!fpm_sample(s,e,r))return false;
   s->sci_enabled=(*v&1u)!=0;s->poweroff=true;return true;
  }
  if(!input&&*v>1)return false;
  if(!fpm_sample(s,e,r))return false;
  if(input)*v=s->sci_enabled?1:0;else s->sci_enabled=!!*v;
  return true;
 }
 if(port!=0xb008||width!=4||!input)return false;
 if(!fpm_sample(s,e,r))return false;
 *v=(uint32_t)s->ticks&0xffffff;return true;
}
