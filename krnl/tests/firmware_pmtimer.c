#include "../../hv/firmware_pmtimer.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static void enable(struct fpm_state *s){
 uint32_t v=0xb001;assert(fpm_config(s,0x40,4,true,&v));
 v=1;assert(fpm_config(s,0x80,1,true,&v));
}
static void feature_profiles(void){
 for(unsigned type=0;type<8;type++){
  struct fpm_features f={.sci_control=true,.timer_irq=true,.s5=true,.s5_type=type};
  struct fpm_state full={0},basic={0};
  assert(fpm_init_features(&full,1,100,1000,&f));
  assert(fpm_init(&basic,1,100,1000));enable(&full);enable(&basic);
  f.s5_type=(type+1)&7;assert(full.features.s5_type==type);
  uint32_t v=0x2001|(type<<10);struct fpm_state old=basic;
  assert(!fpm_io(&basic,1,200,0xb004,2,false,&v)&&!memcmp(&basic,&old,sizeof old));
  old=full;v=0x2001|(((type+1)&7)<<10);
  assert(!fpm_io(&full,1,200,0xb004,2,false,&v)&&!memcmp(&full,&old,sizeof old));
  v=0x2003|(type<<10);
  assert(!fpm_io(&full,1,200,0xb004,2,false,&v)&&!memcmp(&full,&old,sizeof old));
  v=0x2001|(type<<10);
  assert(fpm_io(&full,1,200,0xb004,2,false,&v)&&full.poweroff&&full.sci_enabled);
  assert(!basic.poweroff&&!basic.sci_enabled);
 }
 struct fpm_state invalid={0},before=invalid;
 struct fpm_features f={.timer_irq=true};
 assert(!fpm_init_features(&invalid,1,0,100,&f)&&!memcmp(&invalid,&before,sizeof invalid));
 f=(struct fpm_features){.sci_control=true,.s5=true,.s5_type=8};
 assert(!fpm_init_features(&invalid,1,0,100,&f)&&!memcmp(&invalid,&before,sizeof invalid));
}
int main(void){
 feature_profiles();
 struct fpm_state s={0};
#ifdef TEST_PM_FULL
 const struct fpm_features features={.sci_control=true,.timer_irq=true,.s5=true};
 assert(fpm_init_features(&s,1,100,UINT64_MAX,&features));
#else
 assert(fpm_init(&s,1,100,UINT64_MAX));
#endif
uint32_t v=0;
 assert(fpm_config(&s,0x40,4,false,&v)&&v==1);
 v=1;assert(!fpm_config(&s,0x80,1,true,&v));v=0xb001;assert(fpm_config(&s,0x40,4,true,&v));v=1;assert(fpm_config(&s,0x80,1,true,&v));
 assert(fpm_io(&s,1,10000100,0xb008,4,true,&v)&&v==3579545&&!s.timer_status);
 uint64_t wrap=(UINT64_C(1)<<24)*10000000/3579545+1;
 assert(fpm_io(&s,1,100+wrap,0xb008,4,true,&v)&&v<2&&s.timer_status);
#ifdef TEST_PM_FULL
 assert(fpm_io(&s,1,s.last,0xb000,2,true,&v)&&v==1);
 v=0x0100;assert(fpm_io(&s,1,s.last,0xb000,2,false,&v)&&s.timer_status);
 v=1;assert(fpm_io(&s,1,s.last,0xb000,2,false,&v)&&!s.timer_status);
 assert(fpm_io(&s,1,s.last,0xb002,2,false,&v)&&s.timer_irq_enabled);
 assert(fpm_io(&s,1,s.last,0xb003,1,true,&v)&&v==0);
 assert(fpm_io(&s,1,s.last,0xb002,2,true,&v)&&v==1);
 assert(!fpm_io(&s,1,s.last,0xb001,2,true,&v));
 v=0x2401;assert(!fpm_io(&s,1,s.last,0xb004,2,false,&v)&&!s.poweroff);
 v=0x2001;assert(fpm_io(&s,1,s.last,0xb004,2,false,&v)&&s.poweroff);
#endif
 struct fpm_state old=s;v=0xabcdef;
 assert(!fpm_io(&s,1,100+wrap,6,4,true,&v)&&v==0xabcdef&&!memcmp(&s,&old,sizeof s));
 assert(!fpm_io(&s,1,100+wrap,0xb008,2,true,&v));assert(!fpm_io(&s,1,100+wrap,0xb008,4,false,&v));
 assert(!fpm_config(&s,0x80,1,true,&v));assert(!fpm_config(&s,0x04,2,false,&v));
 assert(!fpm_io(&s,2,100+wrap,0xb008,4,true,&v)&&s.failed&&v==0xabcdef);
 struct fpm_state max={0};assert(fpm_init(&max,3,0,UINT64_MAX));assert(fpm_sample(&max,3,UINT64_MAX)&&max.ticks<UINT64_MAX);
 struct fpm_state back={0};assert(fpm_init(&back,4,10,10));assert(!fpm_sample(&back,4,9)&&back.failed);
 const uint64_t samples[]={0,1,9,10,9999999,10000000,UINT64_C(1)<<32,UINT64_C(1)<<48,UINT64_C(1)<<63,UINT64_MAX-1,UINT64_MAX};
 for(unsigned i=0;i<sizeof samples/sizeof samples[0];i++){
  struct fpm_state oracle={0};assert(fpm_init(&oracle,5,0,UINT64_MAX));
  assert(fpm_sample(&oracle,5,samples[i]));
  uint64_t expected=(uint64_t)(((__uint128_t)samples[i]*3579545)/10000000);
  assert(oracle.ticks==expected);
 }
 struct fpm_state high={0};assert(fpm_init(&high,6,UINT64_MAX-1000,UINT64_MAX));
 assert(fpm_sample(&high,6,UINT64_MAX)&&high.ticks==357);
 struct fpm_state mult={0};assert(fpm_init(&mult,7,0,UINT64_MAX));
 assert(fpm_sample(&mult,7,1000000000)&&mult.timer_status);
 uint64_t ticks=mult.ticks;assert(fpm_sample(&mult,7,1000000000)&&mult.timer_status&&mult.ticks==ticks);
 puts("firmware_pmtimer: PASS (host-only 24-bit PM contract)");
}
