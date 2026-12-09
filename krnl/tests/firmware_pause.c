#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200112L
#include "../../hv/firmware_pause.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define COUNT (FWM_RAM_PAGES+FWM_FLASH_PAGES+FWM_TABLE_PAGES)
#define BASE UINT64_C(0x100000000)
struct heap { uint8_t*bytes; unsigned allocated,live,maps,fail_map,reclaimed_ram; };
static bool page_is_zero(const uint8_t*p){
 const uint64_t*q=(const uint64_t*)p;
 for(size_t i=0;i<4096/sizeof(uint64_t);i++)if(q[i])return false;
 return true;
}
static void reclaim_zeroed_ram(struct heap*h,unsigned upto){
 if(upto>FWM_RAM_PAGES)upto=FWM_RAM_PAGES;
 if(upto>h->reclaimed_ram){
  for(unsigned i=h->reclaimed_ram;i<upto;i++)assert(page_is_zero(h->bytes+(size_t)i*4096));
  (void)madvise(h->bytes+(size_t)h->reclaimed_ram*4096,(size_t)(upto-h->reclaimed_ram)*4096,MADV_DONTNEED);
  h->reclaimed_ram=upto;
 }
}
static uint64_t alloc(void*x){
 struct heap*h=x;unsigned n=++h->allocated;assert(n<=COUNT);
 if(n>4096&&n<=FWM_RAM_PAGES&&((n-1)&4095u)==0)reclaim_zeroed_ram(h,n-1);
 else if(n==FWM_RAM_PAGES+1)reclaim_zeroed_ram(h,FWM_RAM_PAGES);
 if(n<=FWM_RAM_PAGES)memset(h->bytes+(size_t)(n-1)*4096,0xa5,4096);
 h->live++;return BASE+(uint64_t)(n-1)*4096;
}
static bool release(void*x,uint64_t p){struct heap*h=x;assert(p>=BASE&&h->live);h->live--;return true;}
static void*map(void*x,uint64_t p){
 struct heap*h=x;assert(p>=BASE&&p<BASE+(uint64_t)h->allocated*4096&&!(p&4095));
 return ++h->maps==h->fail_map?NULL:h->bytes+(p-BASE);
}
static void verify_unchanged(const struct firmware_memory*m,const struct heap*h,
 const unsigned init_ram[4],const uint8_t ram_before[4][4096],
 const uint8_t*non_ram_before,size_t non_ram_bytes){
 assert(!memcmp(non_ram_before,h->bytes+(size_t)FWM_RAM_PAGES*4096,non_ram_bytes));
 for(unsigned i=0;i<4;i++)assert(!memcmp(ram_before[i],h->bytes+(m->ram[init_ram[i]]-BASE),4096));
 for(unsigned i=0;i<FWM_RAM_PAGES;i++){
  bool is_init=false;
  for(unsigned k=0;k<4;k++)if((m->ram[init_ram[k]]-BASE)/4096==i)is_init=true;
  if(!is_init)assert(page_is_zero(h->bytes+(size_t)i*4096));
 }
}
static bool wb(void*x,uint64_t p){(void)x;return p>=BASE;}
static void put(struct firmware_memory*m,uint64_t a,uint64_t v){assert(fwm_write_ram(m,a,&v,8));}
struct field {uint32_t id;uint64_t value;};
struct vm {
 struct field fields[20];
 unsigned reads,writes,fail_read,fail_write;
 uint32_t written[3];uint64_t values[3];
 bool reenter;struct fpa_state*state;struct firmware_memory*memory;
};
static uint64_t*value(struct vm*v,uint32_t field){
 for(unsigned i=0;i<20;i++)if(v->fields[i].id==field)return &v->fields[i].value;
 assert(false);return NULL;
}
static bool rd(void*x,uint32_t field,uint64_t*out){struct vm*v=x;if(++v->reads==v->fail_read)return false;*out=*value(v,field);return true;}
static bool wr(void*x,uint32_t field,uint64_t val){
 struct vm*v=x;assert(v->writes<3);assert(field==0x681e||field==0x6820||field==0x4824);
 v->written[v->writes]=field;v->values[v->writes++]=val;*value(v,field)=val;
 if(v->reenter)assert(fpa_handle(v->state,v->memory,true,v,rd,wr,NULL)==FAT_FATAL);
 return v->writes!=v->fail_write; /* Includes mutation before failure. */
}
static struct vm initial(void){return (struct vm){.fields={
 {0x4402,40},{0x681e,0x7000},{0x440c,2},{0x6820,0x10206},{0x4824,0},{0x6822,0},
 {0x681a,0x400},{0x4016,0},{0x4408,0},{0x4002,0xc0000000},{0x401e,0xc2},{0x4012,0xc204},
 {0x2802,0},{0x6800,0x80010033},{0x6802,0x1000},{0x6804,0x2668},{0x2806,0x500},
 {0x6808,0},{0x4816,0xa09b},{0x0802,8}}};}
static void rejected(struct firmware_memory*m,struct vm*v){
 struct fpa_state s={0},old=s;struct field before[20];memcpy(before,v->fields,sizeof before);
 assert(fpa_handle(&s,m,true,v,rd,wr,NULL)==FAT_REJECTED&&!v->writes);
 assert(!memcmp(&s,&old,sizeof s)&&!memcmp(before,v->fields,sizeof before));
}
static struct vm real_initial(void){
 struct vm v=initial();
 *value(&v,0x0802)=0x100;*value(&v,0x6808)=0x1000;
 *value(&v,0x4824)=1;
 return v;
}
static void real_pause(struct firmware_memory*m){
 const uint8_t bytes[]={0xf3,0x90};
 assert(fwm_write_ram(m,0x1100,bytes,2));
 struct fpa_state state={0};struct vm v=real_initial();
 assert(fpa_real_handle(&state,m,true,0x100,2,&v,rd,wr)==FAT_COMMITTED);
 assert(state.completed==1&&v.writes==3&&*value(&v,0x681e)==0x102);
 for(unsigned fail=1;fail<=7;fail++){
  state=(struct fpa_state){0};v=real_initial();v.fail_read=fail;
  assert(fpa_real_handle(&state,m,true,0x100,2,&v,rd,wr)==FAT_REJECTED);
  assert(!v.writes&&!state.completed&&!state.failed);
 }
 for(unsigned fail=1;fail<=3;fail++){
  state=(struct fpa_state){0};v=real_initial();v.fail_write=fail;
  assert(fpa_real_handle(&state,m,true,0x100,2,&v,rd,wr)==FAT_FATAL);
  assert(state.failed&&!state.completed&&v.writes==fail);
  unsigned reads=v.reads;
  assert(fpa_real_handle(&state,m,true,0x100,2,&v,rd,wr)==FAT_REJECTED);
  assert(v.reads==reads&&v.writes==fail);
 }
 const struct field bad[]={{0x0802,0x10000},{0x6808,0x1001},
  {0x6820,0},{0x4824,3},{0x6822,1},{0x4016,0x80000020},{0x4408,0x80000000}};
 for(unsigned i=0;i<sizeof bad/sizeof*bad;i++){
  state=(struct fpa_state){0};v=real_initial();*value(&v,bad[i].id)=bad[i].value;
  assert(fpa_real_handle(&state,m,true,0x100,2,&v,rd,wr)==FAT_REJECTED&&!v.writes);
 }
 state=(struct fpa_state){0};v=real_initial();
 assert(fpa_real_handle(&state,m,true,0xffff,2,&v,rd,wr)==FAT_REJECTED&&!v.reads);
 assert(fpa_real_handle(&state,m,true,0x100,1,&v,rd,wr)==FAT_REJECTED&&!v.reads);
 const uint8_t wrong[]={0x90,0x90};assert(fwm_write_ram(m,0x1100,wrong,2));
 assert(fpa_real_handle(&state,m,true,0x100,2,&v,rd,wr)==FAT_REJECTED&&!v.writes);
 assert(fwm_write_ram(m,0x1100,bytes,2));
 m->quarantined=true;v=real_initial();
 assert(fpa_real_handle(&state,m,true,0x100,2,&v,rd,wr)==FAT_REJECTED&&!v.writes);
 m->quarantined=false;
 puts("real-mode PAUSE: owned bytes, segment/event gates, all read/write failures and no retry PASS");
}
#ifdef SYLE_WINDOWS_GUEST
static void windows_user_pause(struct firmware_memory *m){
 const uint64_t rip=UINT64_C(0x00007ff8a28c7bc1);
 uint64_t pml4=0x1000+8*((rip>>39)&511),pdpt=0x2000+8*((rip>>30)&511);
 uint64_t pd=0x3000+8*((rip>>21)&511),pt=0x4000+8*((rip>>12)&511);
 put(m,pml4,0x2027);put(m,pdpt,0x3027);put(m,pd,0x4027);put(m,pt,0x7067);
 const uint8_t bytes[]={0xf3,0x90};
 assert(fwm_write_ram(m,0x7000+(rip&4095),bytes,sizeof bytes));
 struct vm v=initial();struct fpa_state state={0};
 *value(&v,0x681e)=rip;*value(&v,0x0802)=0x33;*value(&v,0x4816)=0x20fb;
 *value(&v,0x6800)=0x80050033;*value(&v,0x6804)=0x26f8;*value(&v,0x2806)=0xd01;
 for(unsigned flags=0x202;flags<=0x206;flags+=4){
  *value(&v,0x6820)=flags;
  assert(fpa_handle(&state,m,true,&v,rd,wr,NULL)==FAT_COMMITTED);
  assert(v.writes==1&&v.written[0]==0x681e&&v.values[0]==rip+2);
  v.writes=0;*value(&v,0x681e)=rip;
 }
 *value(&v,0x401e)|=1u<<25;
 rejected(m,&v);
 *value(&v,0x4002)|=1u<<3;
 assert(fpa_handle(&state,m,true,&v,rd,wr,NULL)==FAT_COMMITTED);
 v.writes=0;*value(&v,0x681e)=rip;
 *value(&v,0x4002)|=1u<<12;
 rejected(m,&v);
 *value(&v,0x4002)&=~(1u<<12);
 put(m,pdpt,0x3023);rejected(m,&v);
}
#endif
int main(void){
 struct heap h={0};struct firmware_memory*m=calloc(1,sizeof*m);assert(m);
 size_t total=(size_t)COUNT*4096;
 h.bytes=mmap(NULL,total,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);assert(h.bytes!=MAP_FAILED);
 uint8_t*code=calloc(1,3653632),*vars=calloc(1,540672);assert(code&&vars);
 struct sg_memory_ops ops={&h,alloc,release,map,wb};assert(fwm_prepare(m,&ops,code,3653632,vars,540672,36));
 real_pause(m);
#ifdef SYLE_WINDOWS_GUEST
 windows_user_pause(m);
 assert(fwm_release(m)&&!h.live);free(code);free(vars);assert(!munmap(h.bytes,total));free(m);
 puts("Windows CPL3 PAUSE: two-byte retirement and supervisor-page rejection PASS");
 return 0;
#endif
 put(m,0x1000,0x2023);put(m,0x2000,0x3023);put(m,0x3000,0xe3);
 const uint8_t pause[]={0xf3,0x90};assert(fwm_write_ram(m,0x7000,pause,2));
 const unsigned init_ram[4]={1,2,3,7};
 uint8_t ram_before[4][4096];
 for(unsigned i=0;i<4;i++)memcpy(ram_before[i],h.bytes+(m->ram[init_ram[i]]-BASE),4096);
 size_t non_ram_bytes=(size_t)(COUNT-FWM_RAM_PAGES)*4096;
 uint8_t*non_ram_before=malloc(non_ram_bytes);assert(non_ram_before);
 memcpy(non_ram_before,h.bytes+(size_t)FWM_RAM_PAGES*4096,non_ram_bytes);
 struct vm v=initial();struct fpa_state s={0};struct fpa_trace t={0};
 assert(fpa_handle(&s,m,true,&v,rd,wr,&t)==FAT_COMMITTED);
 assert(s.completed==1&&!s.failed&&!s.busy&&v.writes==2&&v.written[0]==0x6820&&v.values[0]==0x206&&v.written[1]==0x681e&&v.values[1]==0x7002);
 assert(t.rip==0x7000&&t.length==2&&t.bytes[0]==0xf3&&t.bytes[1]==0x90&&t.available==15);
 verify_unchanged(m,&h,init_ram,ram_before,non_ram_before,non_ram_bytes);
 v=initial();*value(&v,0x6820)=0x206;
 assert(fpa_handle(&s,m,true,&v,rd,wr,NULL)==FAT_COMMITTED&&s.completed==2&&v.writes==1&&v.written[0]==0x681e);
 /* Invalid vectoring payload is ignored only when its valid bit is clear. */
 v=initial();*value(&v,0x4408)=0x1234;
 assert(fpa_handle(&s,m,true,&v,rd,wr,NULL)==FAT_COMMITTED&&s.completed==3);
 for(unsigned shadow=1;shadow<=2;shadow++){
  v=initial();*value(&v,0x4824)=shadow;
  assert(fpa_handle(&s,m,true,&v,rd,wr,NULL)==FAT_COMMITTED&&v.writes==3);
  assert(v.written[1]==0x4824&&v.values[1]==0&&v.written[2]==0x681e);
 }
 v=initial();*value(&v,0x4824)=1;*value(&v,0x6820)=2;rejected(m,&v);
 for(unsigned i=1;i<=20;i++){v=initial();v.fail_read=i;rejected(m,&v);assert(v.reads==i);}
 const struct field invalid[]={
 {0x4402,0x80000028},{0x4402,52},{0x440c,0},{0x440c,1},{0x440c,3},{0x440c,UINT64_C(0x100000002)},
 {0x6820,0x204},{0x6820,0x10306},{0x6820,0x30206},{0x6820,UINT64_MAX},
 {0x4824,3},{0x4824,8},{0x6822,1},{0x681a,0x401},{0x4016,0x80000020},
 {0x4408,0x80000320},{0x4408,UINT64_C(1)<<32},{0x4002,0x80000000},{0x4002,0x40000000},
 {0x4002,UINT64_C(0x1c0000000)},{0x401e,0x42},{0x401e,0x4c2},{0x4012,0xc004},
 {0x4012,UINT64_C(0x10000c204)},{0x2802,1},{0x6800,0x10033},{0x6804,0x3668},
 {0x2806,0xd00},{0x6808,1},{0x4816,0xc09b},{0x4816,UINT64_C(0x10000a09b)},
 {0x0802,0},{0x0802,0xb},{0x0802,0x10008},{0x681e,UINT64_MAX-1},
 {0x681e,UINT64_C(0x7ffffffffffe)},{0x681e,UINT64_C(0x800000000000)}};
 for(unsigned i=0;i<sizeof invalid/sizeof*invalid;i++){v=initial();*value(&v,invalid[i].id)=invalid[i].value;rejected(m,&v);}
 /* The scaling/offset/RDTSC-exit relation is identical in every profile. */
 for(unsigned mask=0;mask<4;mask++){
  v=initial();*value(&v,0x401e)|=1u<<25;
  if(mask&1)*value(&v,0x4002)|=1u<<3;
  if(mask&2)*value(&v,0x4002)|=1u<<12;
  if(mask!=1)rejected(m,&v);
  else{
   struct fpa_state scaled={0};
   assert(fpa_handle(&scaled,m,true,&v,rd,wr,NULL)==FAT_COMMITTED&&scaled.completed==1);
  }
 }
 for(unsigned fail=1;fail<=2;fail++){
  s=(struct fpa_state){0};v=initial();v.fail_write=fail;
  assert(fpa_handle(&s,m,true,&v,rd,wr,NULL)==FAT_FATAL&&s.failed&&!s.busy&&!s.completed&&v.writes==fail);
  assert(*value(&v,0x6820)==0x206);if(fail==2)assert(*value(&v,0x681e)==0x7002);
  unsigned reads=v.reads,writes=v.writes;
  assert(fpa_handle(&s,m,true,&v,rd,wr,NULL)==FAT_REJECTED&&v.reads==reads&&v.writes==writes);
 }
 s=(struct fpa_state){0};v=initial();*value(&v,0x6820)=0x206;v.fail_write=1;
 assert(fpa_handle(&s,m,true,&v,rd,wr,NULL)==FAT_FATAL&&s.failed&&v.writes==1&&*value(&v,0x681e)==0x7002);
 s=(struct fpa_state){0};v=initial();v.reenter=true;v.state=&s;v.memory=m;
 assert(fpa_handle(&s,m,true,&v,rd,wr,NULL)==FAT_FATAL&&s.failed&&!s.completed&&v.writes==1);
 s=(struct fpa_state){.completed=UINT64_MAX};v=initial();
 assert(fpa_handle(&s,m,true,&v,rd,wr,NULL)==FAT_REJECTED&&!v.reads&&!v.writes);
 s=(struct fpa_state){0};assert(fpa_handle(&s,m,false,&v,rd,wr,NULL)==FAT_REJECTED&&!v.reads);
 assert(fpa_handle(&s,m,true,&v,NULL,wr,NULL)==FAT_REJECTED);
 assert(fpa_handle(&s,m,true,&v,rd,NULL,NULL)==FAT_REJECTED);
 assert(fpa_handle(NULL,m,true,&v,rd,wr,NULL)==FAT_REJECTED);
 /* Real instruction fetch rejects wrong opcodes/prefixes and missing bytes. */
 uint8_t*insn=h.bytes+(m->ram[7]-BASE);
 for(unsigned i=0;i<256;i++)if(i!=0xf3){insn[0]=(uint8_t)i;v=initial();rejected(m,&v);}
 insn[0]=0xf3;
 for(unsigned i=0;i<256;i++)if(i!=0x90){insn[1]=(uint8_t)i;v=initial();rejected(m,&v);}
 insn[1]=0x90;
 put(m,0x1000,0x2003);v=initial();rejected(m,&v);put(m,0x1000,0x2023);
 put(m,0x3000,0);v=initial();rejected(m,&v);put(m,0x3000,0xe3);
 m->quarantined=true;v=initial();rejected(m,&v);m->quarantined=false;
 /* Count the real fetch mappings: batching may reduce their number, but
  * failure at every mapping that is actually required must still reject. */
 unsigned map_start=h.maps;v=initial();s=(struct fpa_state){0};
 assert(fpa_handle(&s,m,true,&v,rd,wr,NULL)==FAT_COMMITTED);
 unsigned fetch_maps=h.maps-map_start;assert(fetch_maps);
 for(unsigned fail=1;fail<=fetch_maps;fail++){h.fail_map=h.maps+fail;v=initial();rejected(m,&v);h.fail_map=0;}
 /* 4KiB leaf and cross-page fetch; no need to read past the two-byte opcode. */
 put(m,0x3000,0x4023);put(m,0x4000+7*8,0x7023);v=initial();s=(struct fpa_state){0};
 assert(fpa_handle(&s,m,true,&v,rd,wr,NULL)==FAT_COMMITTED);
 assert(fwm_write_ram(m,0x7fff,pause,2));v=initial();*value(&v,0x681e)=0x7fff;
 rejected(m,&v); /* Second page absent: only F3 is readable. */
 put(m,0x4000+8*8,0x8023);v=initial();*value(&v,0x681e)=0x7fff;
 assert(fpa_handle(&s,m,true,&v,rd,wr,NULL)==FAT_COMMITTED&&*value(&v,0x681e)==0x8001);
 uint8_t zero[2]={0};assert(fwm_write_ram(m,0x7fff,zero,2));
 put(m,0x4000+7*8,0);put(m,0x4000+8*8,0);put(m,0x3000,0xe3);
 verify_unchanged(m,&h,init_ram,ram_before,non_ram_before,non_ram_bytes);
 assert(fwm_release(m)&&!h.live);free(non_ram_before);free(code);free(vars);assert(!munmap(h.bytes,total));free(m);
 puts("firmware PAUSE: owned F3 90, VMCS/control/mode gates, RF/RIP, no memory changes, partial failure stop PASS");
}
