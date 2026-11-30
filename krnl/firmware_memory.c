#include "firmware_memory.h"
#define PAGE UINT64_C(4096)
_Static_assert(FWM_RAM_PAGES%512u==0&&FWM_RAM_SIZE<=UINT64_C(0x40000000),"low EPT layout");
_Static_assert(FWM_RAM_PAGES+FWM_FLASH_PAGES+FWM_TABLE_PAGES<FWM_HASH_SLOTS,"owned set capacity");
static void wipe(void*p,size_t n){unsigned char*b=p;while(n--)*b++=0;}
static void bytes(void*d,const void*s,size_t n){unsigned char*a=d;const unsigned char*b=s;while(n--)*a++=*b++;}
static unsigned hash(uint64_t p){return (unsigned)(((p>>12)*UINT64_C(11400714819323198485))>>(64-FWM_HASH_BITS));}
bool fwm_owned_page(const struct firmware_memory*m,uint64_t p){
 if(!m||!p||(p&(PAGE-1)))return false;
 unsigned h=hash(p);
 for(unsigned n=0;n<FWM_HASH_SLOTS;n++,h=(h+1)&(FWM_HASH_SLOTS-1)){
  if(!m->owned_hash[h])return false;
  if(m->owned_hash[h]==p)return true;
 }return false;
}
static bool record(struct firmware_memory*m,uint64_t p){
 unsigned h=hash(p);
 for(unsigned n=0;n<FWM_HASH_SLOTS;n++,h=(h+1)&(FWM_HASH_SLOTS-1)){
  if(m->owned_hash[h]==p)return false;
  if(!m->owned_hash[h]){m->owned_hash[h]=p;return true;}
 }return false;
}
static bool fresh(const struct firmware_memory*m){
 if(m->prepared||m->quarantined||m->eptp||m->rejected_token||m->mmio_pd_page||m->mmio_pt_count||m->flash_pages||m->physical_bits)return false;
 for(unsigned i=0;i<FWM_MAX_MMIO_BARS;i++)if(m->mmio_pt_pages[i]||m->mmio_bars[i].size)return false;
 for(unsigned i=0;i<FWM_RAM_PAGES;i++)if(m->ram[i])return false;
 for(unsigned i=0;i<FWM_FLASH_PAGES;i++)if(m->flash[i])return false;
 for(unsigned i=0;i<FWM_TABLE_PAGES;i++)if(m->tables[i])return false;
 for(unsigned i=0;i<FWM_HASH_SLOTS;i++)if(m->owned_hash[i])return false;
 return true;
}
static void*map(struct firmware_memory*m,uint64_t p){
 void*v=m->owner.map(m->owner.context,p);
 return v&&!((uintptr_t)v&(PAGE-1))?v:0;
}
static void*alloc(struct firmware_memory*m,uint64_t*slot){
 uint64_t p=m->owner.allocate(m->owner.context);
 if(!p)return 0;
 if((p&(PAGE-1))||p>((UINT64_C(1)<<m->physical_bits)-PAGE)||!record(m,p)){
  m->quarantined=true;m->rejected_token=p;return 0;
 }
 *slot=p;
 if(!m->owner.writeback(m->owner.context,p))return 0;
 void*v=map(m,p);if(!v)return 0;
 wipe(v,PAGE);return v;
}
bool fwm_release(struct firmware_memory*m){
 if(!m)return false;
 if(m->quarantined)return false;
 m->prepared=false;m->eptp=0;
 if(!m->owner.release)return fresh(m);
 bool ok=true;
 for(unsigned i=0;i<FWM_RAM_PAGES;i++)if(m->ram[i]){
  if(m->owner.release(m->owner.context,m->ram[i]))m->ram[i]=0;else ok=false;
 }
 for(unsigned i=0;i<FWM_FLASH_PAGES;i++)if(m->flash[i]){
  if(m->owner.release(m->owner.context,m->flash[i]))m->flash[i]=0;else ok=false;
 }
 for(unsigned i=0;i<FWM_TABLE_PAGES;i++)if(m->tables[i]){
  if(m->owner.release(m->owner.context,m->tables[i]))m->tables[i]=0;else ok=false;
 }
 if(m->mmio_pd_page){
  if(m->owner.release(m->owner.context,m->mmio_pd_page))m->mmio_pd_page=0;else ok=false;
 }
 for(unsigned i=0;i<FWM_MAX_MMIO_BARS;i++){
  if(m->mmio_pt_pages[i]){
   if(m->owner.release(m->owner.context,m->mmio_pt_pages[i]))m->mmio_pt_pages[i]=0;else ok=false;
  }
  m->mmio_bars[i]=(struct fwm_mmio_bar){0};
 }
 if(ok)m->mmio_pt_count=0;
 /* Rebuild membership after partial release. Removing an open-addressed key
  * in place would break probe chains, so rebuild only from retained tokens. */
 wipe(m->owned_hash,sizeof m->owned_hash);
 for(unsigned i=0;i<FWM_RAM_PAGES;i++)if(m->ram[i])(void)record(m,m->ram[i]);
 for(unsigned i=0;i<FWM_FLASH_PAGES;i++)if(m->flash[i])(void)record(m,m->flash[i]);
 for(unsigned i=0;i<FWM_TABLE_PAGES;i++)if(m->tables[i])(void)record(m,m->tables[i]);
 if(m->mmio_pd_page)(void)record(m,m->mmio_pd_page);
 for(unsigned i=0;i<FWM_MAX_MMIO_BARS;i++)if(m->mmio_pt_pages[i])(void)record(m,m->mmio_pt_pages[i]);
#ifdef SYLE_M2_WINDOWS
 if(ok)wipe(&m->win_msrs,sizeof m->win_msrs);
#endif
 if(ok){wipe(&m->owner,sizeof m->owner);wipe(&m->layout,sizeof m->layout);m->flash_pages=0;m->physical_bits=0;}
 return ok;
}
static bool ram_copy(struct firmware_memory*m,uint64_t a,void*buffer,size_t n,bool write){
 if(!m||!m->prepared||m->quarantined||!buffer||!fwm_ram_range(a,n))return false;
 unsigned char*b=buffer;
 while(n){unsigned off=a&(PAGE-1);size_t k=PAGE-off;if(k>n)k=n;
  unsigned char*p=map(m,m->ram[fwm_ram_index(a)]);if(!p)return false;
  if(write)bytes(p+off,b,k);else bytes(b,p+off,k);
  a+=k;b+=k;n-=k;
 }return true;
}
bool fwm_read_ram(struct firmware_memory*m,uint64_t a,void*b,size_t n){return ram_copy(m,a,b,n,false);}
bool fwm_write_ram(struct firmware_memory*m,uint64_t a,const void*b,size_t n){return ram_copy(m,a,(void*)b,n,true);}
bool fwm_prepare(struct firmware_memory*m,const struct sg_memory_ops*o,
 const void*code,size_t code_size,const void*vars,size_t vars_size,unsigned physical_bits){
 const struct fwl_request request={FWM_RAM_SIZE,code_size,vars_size,physical_bits};
 const struct fwl_request*r=&request;struct fwl_plan p;
 if(!m||!o||!o->allocate||!o->release||!o->map||!o->writeback||!fresh(m)||
 !code||!vars||r->ram_size!=FWM_RAM_SIZE||
 !fwl_plan_build(r,&p)||r->code_size>FWM_FLASH_MAX||r->vars_size>FWM_FLASH_MAX-r->code_size)return false;
 m->owner=*o;m->layout=p;m->physical_bits=r->physical_bits;
 m->flash_pages=(unsigned)((r->code_size+r->vars_size)/PAGE);
 for(unsigned i=0;i<FWM_RAM_PAGES;i++)if(!alloc(m,&m->ram[i]))goto fail;
 for(unsigned i=0;i<m->flash_pages;i++){
  void*v=alloc(m,&m->flash[i]);if(!v)goto fail;
  uint64_t off=(uint64_t)i*PAGE;
  if(off<r->vars_size)bytes(v,(const unsigned char*)vars+off,PAGE);
  else bytes(v,(const unsigned char*)code+off-r->vars_size,PAGE);
 }
 for(unsigned i=0;i<FWM_TABLE_PAGES;i++)if(!alloc(m,&m->tables[i]))goto fail;
 uint64_t*root=map(m,m->tables[0]),*pdpt=map(m,m->tables[1]);
 uint64_t*lo=map(m,m->tables[2]),*hi=map(m,m->tables[3]);
 if(!root||!pdpt||!lo||!hi)goto fail;
 root[0]=m->tables[1]|7;pdpt[0]=m->tables[2]|7;pdpt[3]=m->tables[3]|7;
 for(unsigned i=0;i<FWM_RAM_TABLES;i++){
  uint64_t gpa=fwm_page_gpa(i*512);
  if(gpa>=FWL_TOP && !(i%512)){
   unsigned index=FWM_FLASH_TABLE_START+2+(unsigned)((gpa-FWL_TOP)>>30);
   pdpt[gpa>>30]=m->tables[index]|7;
   lo=map(m,m->tables[index]);if(!lo)goto fail;
  }
  uint64_t*pt=map(m,m->tables[4+i]);if(!pt)goto fail;lo[i%512]=m->tables[4+i]|7;
  for(unsigned j=0;j<512;j++)pt[j]=m->ram[i*512+j]|7|fwm_leaf_type(m,fwm_page_gpa(i*512+j));
 }
 /* Flash occupies a suffix of the final 4MiB. Only populated PT parents are
  * installed; the rest of high GPA and every intermediate hole stays absent. */
 for(unsigned i=0;i<m->flash_pages;i++){
  uint64_t gpa=p.vars.base+(uint64_t)i*PAGE;
  unsigned di=(unsigned)((gpa>>21)&511),ti=(unsigned)((gpa>>12)&511);
  if(di<510)goto fail;
  unsigned table=FWM_FLASH_TABLE_START+(di-510);uint64_t*pt=map(m,m->tables[table]);if(!pt)goto fail;
  hi[di]=m->tables[table]|7;
  pt[ti]=m->flash[i]|(gpa<p.code.base?1:5)|fwm_leaf_type(m,gpa);
 }
 m->eptp=m->tables[0]|0x1e;m->prepared=true;return true;
fail:
 (void)fwm_release(m);return false;
}

#ifdef SYLE_M2_WINDOWS
/* All guest vCPUs must be stopped. Keep identity and permissions exact and
 * require single-context INVEPT before the next entry. */
bool fwm_warm_reset(struct firmware_memory *m,const uint8_t *code,size_t size){
 if(!m||!m->prepared||m->quarantined||!code||size!=m->layout.code.size)return false;
 for(unsigned i=0;i<FWM_RAM_PAGES;i++){
  void *page=map(m,m->ram[i]);if(!page)return false;
  wipe(page,PAGE);
 }
 unsigned vars_pages=m->layout.vars.size/PAGE;
 for(unsigned i=vars_pages;i<m->flash_pages;i++){
  void *page=map(m,m->flash[i]);if(!page)return false;
  bytes(page,code+(i-vars_pages)*PAGE,PAGE);
 }
 m->win_msrs=(struct win_cpu_msrs){0};
 return fwm_update_types(m);
}
bool fwm_update_types(struct firmware_memory*m){
 if(!m->prepared||m->quarantined)return false;
 for(unsigned i=0;i<FWM_RAM_TABLES;i++){
  if(!fwm_owned_page(m,m->tables[4+i]))return false;
  uint64_t*pt=map(m,m->tables[4+i]);if(!pt)return false;
  for(unsigned j=0;j<512;j++){
   unsigned page=i*512+j;uint64_t expected=m->ram[page]|7;
   if((pt[j]&~UINT64_C(0x38))!=expected)return false;
   pt[j]=expected|fwm_leaf_type(m,fwm_page_gpa(page));
  }
 }
 for(unsigned i=0;i<m->flash_pages;i++){
  uint64_t gpa=m->layout.vars.base+(uint64_t)i*PAGE;
  unsigned slot=FWM_FLASH_TABLE_START+((gpa-0xffc00000u)>>21);
  if(slot>=FWM_TABLE_PAGES||!fwm_owned_page(m,m->tables[slot]))return false;
  uint64_t*pt=map(m,m->tables[slot]);if(!pt)return false;
  unsigned j=(gpa>>12)&511;uint64_t expected=m->flash[i]|(gpa<m->layout.code.base?1:5);
  if((pt[j]&~UINT64_C(0x38))!=expected)return false;
  pt[j]=expected|fwm_leaf_type(m,gpa);
 }
 return true;
}
#endif

bool fwm_map_mmio_bar(struct firmware_memory*m,unsigned slot,uint64_t gpa,uint64_t hpa,size_t size){
 if(!m||!m->prepared||m->quarantined||slot>=FWM_MAX_MMIO_BARS||!size||(size&(PAGE-1))||size>0x200000u)return false;
 if((gpa&(PAGE-1))||(hpa&(PAGE-1)))return false;
 if(gpa<UINT64_C(0x80000000)||gpa+size>UINT64_C(0xfec00000))return false;
 unsigned pi=(unsigned)((gpa>>30)&511),end_pi=(unsigned)(((gpa+size-1)>>30)&511);
 unsigned di=(unsigned)((gpa>>21)&511),end_di=(unsigned)(((gpa+size-1)>>21)&511);
 if(pi!=end_pi||di!=end_di||(pi!=2u&&pi!=3u))return false;
 uint64_t*pdpt=map(m,m->tables[1]);if(!pdpt)return false;
 /* Clear previous PTEs owned by this slot only (other slots may share the same 2MiB PT). */
 if(m->mmio_bars[slot].size){
  uint64_t old_gpa=m->mmio_bars[slot].gpa;
  unsigned old_pi=(unsigned)((old_gpa>>30)&511);
  unsigned old_di=(unsigned)((old_gpa>>21)&511);
  uint64_t old_pd_pa=(old_pi==3u)?m->tables[3]:m->mmio_pd_page;
  if(old_pd_pa){
   uint64_t*old_pd=map(m,old_pd_pa);
   if(old_pd&&(old_pd[old_di]&~UINT64_C(0xfff))){
    uint64_t*old_pt=map(m,old_pd[old_di]&~UINT64_C(0xfff));
    if(old_pt){
     unsigned old_ti=(unsigned)((old_gpa>>12)&511);
     unsigned old_pages=(unsigned)(m->mmio_bars[slot].size/PAGE);
     for(unsigned i=0;i<old_pages;i++)old_pt[old_ti+i]=0;
    }
   }
  }
  m->mmio_bars[slot]=(struct fwm_mmio_bar){0};
 }
 uint64_t*pd=0;
 if(pi==3u){
  pd=map(m,m->tables[3]);if(!pd)return false;
 }else{
  if(!m->mmio_pd_page){
   pd=alloc(m,&m->mmio_pd_page);if(!pd)return false;
   pdpt[2]=m->mmio_pd_page|7u;
  }else{
   pd=map(m,m->mmio_pd_page);if(!pd)return false;
  }
 }
 uint64_t*pt=0;
 uint64_t pt_pa=pd[di]&~UINT64_C(0xfff);
 if(pt_pa){
  pt=map(m,pt_pa);if(!pt)return false;
 }else{
  if(m->mmio_pt_count>=FWM_MAX_MMIO_BARS)return false;
  pt=alloc(m,&m->mmio_pt_pages[m->mmio_pt_count]);if(!pt)return false;
  pt_pa=m->mmio_pt_pages[m->mmio_pt_count++];
  pd[di]=pt_pa|7u;
 }
 unsigned ti=(unsigned)((gpa>>12)&511);
 unsigned pages=(unsigned)(size/PAGE);
 for(unsigned i=0;i<pages;i++)pt[ti+i]=(hpa+(uint64_t)i*PAGE)|3u; /* RW, UC, NX */
 m->mmio_bars[slot]=(struct fwm_mmio_bar){.gpa=gpa,.hpa=hpa,.size=size,.large=false};
 return true;
}

bool fwm_map_mmio_bar_large(struct firmware_memory*m,unsigned slot,uint64_t gpa,uint64_t hpa,size_t size,bool wc){
 const uint64_t LARGE=UINT64_C(0x200000);
 if(!m||!m->prepared||m->quarantined||slot>=FWM_MAX_MMIO_BARS||!size||(size&(LARGE-1)))return false;
 if((gpa&(LARGE-1))||(hpa&(LARGE-1)))return false;
 if(gpa<UINT64_C(0x80000000)||gpa+size>UINT64_C(0xfec00000))return false;
 uint64_t*pdpt=map(m,m->tables[1]);if(!pdpt)return false;
 /* Clear previous 2MiB PDEs owned by this slot if remapping */
 if(m->mmio_bars[slot].size&&m->mmio_bars[slot].large){
  uint64_t old_gpa=m->mmio_bars[slot].gpa;
  size_t old_cnt=m->mmio_bars[slot].size/LARGE;
  for(size_t k=0;k<old_cnt;k++){
   uint64_t cur=old_gpa+k*LARGE;
   unsigned opi=(unsigned)((cur>>30)&511),odi=(unsigned)((cur>>21)&511);
   uint64_t opd_pa=(opi==3u)?m->tables[3]:m->mmio_pd_page;
   if(opd_pa){
    uint64_t*opd=map(m,opd_pa);
    if(opd)opd[odi]=0;
   }
  }
  m->mmio_bars[slot]=(struct fwm_mmio_bar){0};
 }
 uint64_t mem_type=wc?(UINT64_C(1)<<3):0u; /* WC=1, UC=0 */
 size_t cnt=size/LARGE;
 for(size_t k=0;k<cnt;k++){
  uint64_t cur_gpa=gpa+k*LARGE,cur_hpa=hpa+k*LARGE;
  unsigned pi=(unsigned)((cur_gpa>>30)&511),di=(unsigned)((cur_gpa>>21)&511);
  if(pi!=2u&&pi!=3u)return false;
  uint64_t*pd=0;
  if(pi==3u){
   pd=map(m,m->tables[3]);if(!pd)return false;
  }else{
   if(!m->mmio_pd_page){
    pd=alloc(m,&m->mmio_pd_page);if(!pd)return false;
    pdpt[2]=m->mmio_pd_page|7u;
   }else{
    pd=map(m,m->mmio_pd_page);if(!pd)return false;
   }
  }
  pd[di]=cur_hpa|(UINT64_C(1)<<7)|mem_type|3u; /* 2MiB large page, RW, NX */
 }
 m->mmio_bars[slot]=(struct fwm_mmio_bar){.gpa=gpa,.hpa=hpa,.size=size,.large=true};
 return true;
}
