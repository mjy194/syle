#include "../../hvpp/hv/host/host_reference_clock.h"
#include <assert.h>
#include <stdio.h>
static struct {struct firmware_reference_clock reference_clock;} host_pool;
static struct firmware_reference_clock a,b;
static uint64_t now;
static bool fast;
static unsigned reads,writes,frees;
static unsigned fallback_calls,bad_cpu_at,bad_epoch_at,backward_at;
static bool fail_sample,fail_write,fail_free,fail_alloc,fail_map,fail_register;
static uint8_t page_view[4096];
static unsigned allocs;
static uint64_t pmm_alloc_page(void){allocs++;return fail_alloc?0:0x1000;}
static void *paging_phys_to_virt(uint64_t page){assert(page==0x1000);return fail_map?0:page_view;}
static uint32_t m2_hv_ref_read(const struct firmware_reference_clock *clock,struct firmware_reference_sample *sample){assert(clock==&a||clock==&b);*sample=(struct firmware_reference_sample){.ticks=now,.tsc=100,.scale=UINT64_C(1)<<32};reads++;return fast?9:0;}
static bool fallback(void *ctx,struct lhc_sample *s){assert(ctx==&a||ctx==&b);fallback_calls++;*s=(struct lhc_sample){.tsc=now-(fallback_calls==backward_at),.epoch=fallback_calls==bad_epoch_at?8:7,.cpu=fallback_calls==bad_cpu_at?4:3};return !fail_sample;}
static bool lvn_write_reference_tsc_page_msr(uint64_t value){assert(value==0||value==0x1001);writes++;return value? !fail_register:!fail_write;}
static bool pmm_free_page(uint64_t page){assert(page==0x1000);frees++;return !fail_free;}
static const struct firmware_reference_clock_ops ops={pmm_alloc_page,paging_phys_to_virt,lvn_write_reference_tsc_page_msr,pmm_free_page,m2_hv_ref_read};
static bool m2_hv_ref_stop(struct lhcr_source *source){return frc_stop(&host_pool.reference_clock,source,&ops);}
static bool m2_hv_ref_page_start(struct lhcr_source *source,uint64_t last){return frc_page_start(&host_pool.reference_clock,source,last,&ops);}
static void boot_reference_abi(void){
 struct syle_hv_tsc_page page={.sequence=9,.scale=UINT64_C(1)<<63,.offset=7};
 struct firmware_reference_clock clock={.view=&page,.verified_sequence=9};
 struct firmware_reference_sample sample={0};
 assert(!syle_hv_ref_read(0,&sample)&&!syle_hv_ref_read(&clock,0));
 assert(syle_hv_ref_read(&clock,&sample)==9&&sample.scale==page.scale);
 assert(sample.ticks==(sample.tsc>>1)+page.offset);
 assert(syle_hv_ref_sequence_valid(&clock,9)&&!syle_hv_ref_sequence_valid(&clock,8));
 clock.closing=true;
 assert(!syle_hv_ref_sequence_valid(&clock,9));
 clock.closing=false;page.sequence=10;
 assert(!syle_hv_ref_sequence_valid(&clock,9));
 page.sequence=0;
 struct firmware_reference_sample untouched=sample;
 assert(!syle_hv_ref_read(&clock,&sample)&&sample.tsc==untouched.tsc&&sample.ticks==untouched.ticks);
}
int main(void){
 boot_reference_abi();
 a.read=b.read=m2_hv_ref_read;
 a.fallback=(struct lhcr_source){.sample=fallback,.ctx=&a};b.fallback=(struct lhcr_source){.sample=fallback,.ctx=&b};
 a.fallback.properties.cpu=b.fallback.properties.cpu=3;
 a.fallback.properties.epoch=b.fallback.properties.epoch=7;
 struct lhc_sample s;
 now=100;assert(frc_sample(&a,&s)&&s.tsc==100&&a.last==100&&!b.last);
 now=200;assert(frc_sample(&b,&s)&&b.last==200&&a.last==100);
 now=99;assert(!frc_sample(&a,&s)&&a.last==100&&b.last==200);
 fail_sample=true;now=300;assert(!frc_sample(&a,&s)&&a.last==100);fail_sample=false;
 fast=true;now=350;assert(frc_sample(&a,&s)&&a.verified_sequence==9&&a.fast_reads==1&&a.last==350&&b.last==200);
 now=360;assert(frc_sample(&a,&s)&&a.fast_reads==2&&a.last==360);fast=false;
 for(unsigned path=0;path<3;path++)for(unsigned mismatch=0;mismatch<2;mismatch++){
  fast=path!=0;fallback_calls=0;bad_cpu_at=mismatch?0:(path==2?2:1);bad_epoch_at=mismatch?(path==2?2:1):0;
  a.last=300;a.verified_sequence=0;now=400;s=(struct lhc_sample){.tsc=123,.epoch=456,.cpu=789};
  assert(!frc_sample(&a,&s)&&a.last==300&&!a.verified_sequence);
  assert(s.tsc==123&&s.epoch==456&&s.cpu==789&&b.last==200);
 }
 bad_cpu_at=bad_epoch_at=0;fallback_calls=0;backward_at=2;fast=true;a.verified_sequence=0;now=400;
 assert(!frc_sample(&a,&s)&&a.last==300&&!a.verified_sequence&&s.tsc==123);
 backward_at=0;fallback_calls=0;assert(frc_sample(&a,&s)&&a.last==400&&a.verified_sequence==9);
 fast=false;fail_sample=true;s.tsc=123;assert(!frc_sample(&a,&s)&&s.tsc==123&&a.last==400);fail_sample=false;
 assert(!frc_sample(0,&s)&&!frc_sample(&a,0));
 for(unsigned failure=0;failure<3;failure++){
  host_pool.reference_clock=(struct firmware_reference_clock){.fallback=a.fallback,.page=0x1000,.attached=true};
  struct lhcr_source source={.sample=frc_sample,.ctx=&host_pool.reference_clock};
  writes=frees=0;fail_write=failure==1;fail_free=failure==2;
  bool ok=m2_hv_ref_stop(&source);assert(ok==(failure==0)&&writes==1&&frees==(failure!=1));
  if(!ok){assert(host_pool.reference_clock.page==0x1000&&source.sample==frc_sample&&host_pool.reference_clock.closing);assert(!source.sample(source.ctx,&s));fail_write=fail_free=false;assert(m2_hv_ref_stop(&source));}
  assert(!host_pool.reference_clock.page&&source.sample==fallback&&source.ctx==&a);
  now=400;assert(source.sample(source.ctx,&s)&&s.tsc==400);
  unsigned before=frees;assert(m2_hv_ref_stop(&source)&&frees==before&&source.sample==fallback);
 }
 for(unsigned failure=0;failure<7;failure++){
  host_pool.reference_clock=(struct firmware_reference_clock){0};
  struct lhcr_source source=a.fallback;
  fail_alloc=failure==1;fail_map=failure==2||failure==3;fail_free=failure==3;
  fail_register=failure>=4;fail_write=failure==5; if(failure==6)fail_free=true;
  writes=frees=allocs=0;
  for(unsigned i=0;i<4096;i++)page_view[i]=255;
  bool ok=m2_hv_ref_page_start(&source,10);
  assert(ok==(failure!=3&&failure!=5&&failure!=6)&&allocs==1);
  if(!failure){
   assert(host_pool.reference_clock.attached&&source.sample==frc_sample&&source.ctx==&host_pool.reference_clock);
   for(unsigned i=0;i<4096;i++)assert(!page_view[i]);
   assert(!m2_hv_ref_page_start(&source,10)&&allocs==1);
  }else if(!ok){
   assert(host_pool.reference_clock.page==0x1000&&host_pool.reference_clock.closing&&source.sample==fallback);
   assert(!m2_hv_ref_page_start(&source,10)&&allocs==1);
  }else assert(!host_pool.reference_clock.page&&source.sample==fallback);
  unsigned prior_writes=writes;bool attached=host_pool.reference_clock.attached;
  fail_write=fail_free=false;assert(m2_hv_ref_stop(&source));
  assert(writes==prior_writes+attached&&!host_pool.reference_clock.page&&source.sample==fallback);
 }
 unsigned old_allocs=allocs;
 struct lhcr_source source=a.fallback;
 assert(!frc_page_start(0,&source,0,&ops));
 assert(!frc_page_start(&a,0,0,&ops));
 assert(!frc_page_start(&a,&source,0,0));
 struct firmware_reference_clock_ops invalid=ops;invalid.read=0;
 assert(!frc_page_start(&a,&source,0,&invalid)&&allocs==old_allocs);
 assert(!frc_stop(0,&source,&ops)&&!frc_stop(&a,0,&ops)&&!frc_stop(&a,&source,0));
 puts("Host reference clock: callback context, monotonic isolation, retained failed cleanup and restored fallback PASS");
}
