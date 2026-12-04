#include "firmware_display.h"
/* Supervisor-only, stopped-vCPU scanout. No guest address is a host pointer.
 * The boot GOP mapping is prevalidated and reserved by PMM/paging. */
static struct syle_framebuffer target;
static struct fdp_stats stats;
static bool bound;
static uint32_t row[1024];
static uint32_t shadow[768][1024];
static bool shadow_valid;
static uint32_t last_w, last_h;
#ifdef SYLE_KERNEL
extern void log_output_mode(unsigned);
#endif
#ifdef SYLE_WINDOWS_GUEST
static uint64_t display_tsc(void){
 uint32_t lo,hi;
 __asm__ volatile("lfence;rdtsc;lfence":"=a"(lo),"=d"(hi)::"memory");
 return ((uint64_t)hi<<32)|lo;
}
#endif
static void clear(void){if(!bound)return;shadow_valid=false;volatile uint32_t*p=(void*)(uintptr_t)target.base;for(uint32_t y=0;y<target.height;y++)for(uint32_t x=0;x<target.width;x++)p[(uint64_t)y*target.stride+x]=0;}
bool firmware_display_bind(const struct syle_framebuffer*f){
 if(bound||!f||f->valid!=1||f->format>1||!f->base||(f->base&3)||!f->width||!f->height||f->width>8192||f->height>8192||f->stride<f->width||f->stride>8192||
 (uint64_t)f->stride*f->height*4>f->size||f->base>UINT64_MAX-f->size)return false;
 target=*f;bound=true;return true;
}
void firmware_display_reset(void){stats=(struct fdp_stats){0};}
struct fdp_stats firmware_display_stats(void){return stats;}
void firmware_display_revoke(void){if(stats.frames)clear();stats.active=false;}
bool firmware_display_present(struct firmware_memory*m,const struct frfb_state*s,uint64_t reference,bool force){
 if(!bound||!m||!m->prepared||m->quarantined||!s)return false;
 if(!s->active)return true;
 if(!force&&stats.frames&&reference-stats.last_reference<1000000)return true;
#ifdef SYLE_WINDOWS_GUEST
 uint64_t start=display_tsc();
#endif
#ifdef SYLE_KERNEL
 if(!stats.frames){log_output_mode(1);clear();}
#endif
 const struct ramfb_config*c=&s->config;
 if(!c->width||!c->height||c->width>1024||c->height>768||c->stride<c->width*4||!c->span||c->address>=FWM_RAM_SIZE||c->span>FWM_RAM_SIZE-c->address)return false;
 for(uint64_t p=c->address/4096;p<=(c->address+c->span-1)/4096;p++)if(!fwm_owned_page(m,m->ram[p]))return false;
 if(c->width!=last_w||c->height!=last_h){clear();last_w=c->width;last_h=c->height;}
 uint32_t scale=(target.width>=c->width*2&&target.height>=c->height*2)?2u:1u;
 uint32_t width=c->width*scale,height=c->height*scale;
 bool shrink=width>target.width||height>target.height;
 if(shrink){
  if(target.width*c->height<=target.height*c->width){
   width=target.width;height=c->height*width/c->width;
  }else{
   height=target.height;width=c->width*height/c->height;
  }
  if(!width)width=1;
  if(!height)height=1;
 }
 uint32_t off_x=((target.width-width)/2u)&~1u;
 uint32_t off_y=(target.height-height)/2u;
 uint32_t dest_y=0,next_source_y=0;
 uint32_t lit=0;
 uint64_t hash=UINT64_C(1469598103934665603);volatile uint32_t*p=(void*)(uintptr_t)target.base;
 for(uint32_t y=0;y<c->height;y++){
  if(!fwm_read_ram(m,c->address+(uint64_t)y*c->stride,row,c->width*4))return false;
  bool dirty=!shadow_valid;
  uint32_t *sh=shadow[y];
  for(uint32_t x=0;x<c->width;x++){
   uint32_t v=row[x]&0xffffff;lit+=(v&0xf8f8f8u)!=0;hash^=v;hash*=UINT64_C(1099511628211);
   if(target.format==0)v=((v&255)<<16)|(v&0xff00)|((v>>16)&255);
   if(sh[x]!=v){sh[x]=v;dirty=true;}
  }
  if(shrink){
   if(dest_y<height&&y==next_source_y){
    if(dirty){
     volatile uint32_t *dst=p+(uint64_t)(off_y+dest_y)*target.stride+off_x;
     for(uint32_t x=0;x<width;x++)dst[x]=sh[x*c->width/width];
    }
    next_source_y=++dest_y*c->height/height;
   }
  }else if(dirty){
   if(scale==2u){
    volatile uint32_t *dst0=p+(uint64_t)(off_y+y*2u)*target.stride+off_x;
    volatile uint32_t *dst1=dst0+target.stride;
    if(((uintptr_t)dst0|(uintptr_t)dst1)&7u){
     for(uint32_t x=0;x<c->width;x++)dst0[2*x]=dst0[2*x+1]=dst1[2*x]=dst1[2*x+1]=sh[x];
     continue;
    }
    for(uint32_t x=0;x<c->width;x++){
     uint64_t pair=(uint64_t)sh[x]|((uint64_t)sh[x]<<32);
     ((volatile uint64_t *)dst0)[x]=pair;
     ((volatile uint64_t *)dst1)[x]=pair;
    }
   }else{
    volatile uint32_t *dst=p+(uint64_t)(off_y+y)*target.stride+off_x;
    uint32_t x=0;
    if((uintptr_t)dst&7u) {dst[0]=sh[0];x=1;}
    for(;x+1<c->width;x+=2){
     uint64_t pair=(uint64_t)sh[x]|((uint64_t)sh[x+1]<<32);
     *(volatile uint64_t *)(dst+x)=pair;
    }
    if(x<c->width)dst[x]=sh[x];
   }
  }
 }
#ifdef SYLE_WINDOWS_GUEST
 stats.present_ticks+=display_tsc()-start;
#endif
 stats.source_gpa=c->address;stats.source_generation=s->configurations;
 stats.lit_pixels=lit;stats.frame_pixels=c->width*c->height;
 shadow_valid=true;
 stats.frames++;stats.pixels+=(uint64_t)c->width*c->height;stats.last_hash=hash;stats.last_reference=reference;stats.active=true;return true;
}
