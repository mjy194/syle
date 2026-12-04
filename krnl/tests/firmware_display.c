#include "../../hv/firmware_display.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static struct firmware_memory memory;
static uint8_t *ram;
static bool allow=true;
/* The test isolates scanout's caller contract; real ownership/map behavior is
 * separately exercised by firmware_memory and native lifecycle validation. */
bool fwm_owned_page(const struct firmware_memory*m,uint64_t p){return m==&memory&&allow&&p&&!(p&4095);}
bool fwm_read_ram(struct firmware_memory*m,uint64_t a,void*p,size_t n){if(m!=&memory||a>FWM_RAM_SIZE||n>FWM_RAM_SIZE-a)return false;memcpy(p,ram+a,n);return true;}
/* Exercise the real 1024x768 guest scanout against smaller firmware modes. */
static void check_small_target(unsigned w,unsigned h){
 unsigned stride=w+1;
 uint32_t *pixels=calloc((size_t)stride*h+2,sizeof(*pixels));assert(pixels);
 struct syle_framebuffer fb={.base=(uintptr_t)(pixels+1),.size=(size_t)stride*h*4,
                             .width=w,.height=h,.stride=stride,.format=1,.valid=1};
 assert(firmware_display_bind(&fb));
 memory.prepared=true;ram=calloc(1,4096+1024*768*4);assert(ram);
 for(unsigned i=0;i<=768;i++)memory.ram[i]=4096+(uint64_t)i*4096;
 struct frfb_state guest={.active=true,.config={.address=4096,.width=1024,.height=768,.stride=4096,.span=1024*768*4}};
 uint32_t *src=(uint32_t *)(ram+4096);
 for(unsigned i=0;i<1024*768;i++)src[i]=i+1;
 assert(firmware_display_present(&memory,&guest,1,true));
 unsigned dw=w,dh=w*768/1024;
 if(dh>h){dw=h*1024/768;dh=h;}
 unsigned x0=((w-dw)/2)&~1u,y0=(h-dh)/2;
 for(unsigned y=0;y<h;y++)for(unsigned x=0;x<stride;x++){
  uint32_t want=0;
  if(x>=x0&&x<x0+dw&&y>=y0&&y<y0+dh)
   want=src[(y-y0)*768/dh*1024+(x-x0)*1024/dw];
  assert(pixels[1+y*stride+x]==want);
 }
 assert(pixels[0]==0&&pixels[1+h*stride]==0);
 src[0]=42;assert(firmware_display_present(&memory,&guest,2,true));
 assert(pixels[1+y0*stride+x0]==42);
 free(pixels);free(ram);
}
int main(int argc,char **argv){
 if(argc==3){check_small_target(atoi(argv[1]),atoi(argv[2]));return 0;}
 ram=calloc(1,FWM_RAM_SIZE);assert(ram);uint32_t*host=calloc(1024*768+2,4);assert(host);host[1024*768]=0xdeadbeef;
 struct syle_framebuffer fb={.base=(uintptr_t)host,.size=1024*768*4,.width=1024,.height=768,.stride=1024,.format=0,.valid=1};
 struct syle_framebuffer bad=fb;bad.size--;assert(!firmware_display_bind(&bad));assert(firmware_display_bind(&fb));assert(!firmware_display_bind(&fb));
 memory.prepared=true;for(unsigned i=0;i<FWM_RAM_PAGES;i++)memory.ram[i]=0x100000+(uint64_t)i*4096;
 struct frfb_state state={.active=true,.config={.address=4096,.width=16,.height=16,.stride=64,.span=1024}};
 for(unsigned i=0;i<256;i++)((uint32_t*)(ram+4096))[i]=0x123456;
 /* The 16x16 guest image is doubled and centered in the host scanout. */
 uint32_t *image=host+368*1024+496;
 assert(firmware_display_present(&memory,&state,1,false));
 assert(image[0]==0x563412&&image[31*1024+31]==0x563412&&image[32]==0);
 assert(firmware_display_stats().lit_pixels==256&&firmware_display_stats().frame_pixels==256);
 uint64_t first_ticks=firmware_display_stats().present_ticks;
#ifdef SYLE_WINDOWS_GUEST
 assert(first_ticks>0);
#endif
 assert(firmware_display_stats().frames==1);assert(firmware_display_present(&memory,&state,2,false)&&firmware_display_stats().frames==1);
 assert(firmware_display_stats().present_ticks==first_ticks);
 ((uint32_t*)(ram+4096))[0]=0xabcdef;assert(firmware_display_present(&memory,&state,2,true)&&image[0]==0xefcdab);
 memset(ram+4096,0,1024);
 assert(firmware_display_present(&memory,&state,3,true)&&firmware_display_stats().lit_pixels==0);
 ((uint32_t*)(ram+4096))[42]=0x080000;
 assert(firmware_display_present(&memory,&state,4,true)&&firmware_display_stats().lit_pixels==1);
 /* A guest mode change can precede the next permitted scanout. */
 state.config.address=8192;state.configurations++;
 ((uint32_t*)(ram+8192))[0]=0x112233;
 assert(firmware_display_present(&memory,&state,5,false));
 assert(firmware_display_stats().source_gpa==4096&&firmware_display_stats().source_generation==0);
 assert(firmware_display_present(&memory,&state,5,true));
 assert(firmware_display_stats().source_gpa==8192&&firmware_display_stats().source_generation==1);
 assert(image[0]==0x332211);
 allow=false;assert(!firmware_display_present(&memory,&state,2000000,true));allow=true;
 state.config.address=UINT64_MAX-100;assert(!firmware_display_present(&memory,&state,2000000,true));state.config.address=4096;
 memory.prepared=false;assert(!firmware_display_present(&memory,&state,2000000,true));memory.prepared=true;
 firmware_display_revoke();assert(!firmware_display_stats().active&&image[0]==0&&host[1024*768]==0xdeadbeef);
 firmware_display_reset();assert(firmware_display_stats().frames==0);
 free(host);free(ram);puts("display: destination bounds, RGB/BGR conversion, row stride, cadence, forced frame, owner rejection and revoke PASS");
}
