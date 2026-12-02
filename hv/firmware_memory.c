#include "firmware_memory.h"
#include "pci_mmio_window.h"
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
 if(m->paging_policy||m->startup_paging_policy||m->prepared||m->quarantined||m->eptp||m->rejected_token||m->mmio_pd_page||m->mmio_pt_count||m->flash_pages||m->physical_bits)return false;
 for(unsigned i=0;i<FWM_MAX_MMIO_BARS;i++)if(m->mmio_pt_pages[i]||m->mmio_bars[i].size)return false;
 for(unsigned i=0;i<FWM_MMIO_HIGH_PDS;i++)if(m->mmio_high_pd_pages[i])return false;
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
 for(unsigned i=0;i<FWM_MMIO_HIGH_PDS;i++)if(m->mmio_high_pd_pages[i]){
  if(m->owner.release(m->owner.context,m->mmio_high_pd_pages[i]))m->mmio_high_pd_pages[i]=0;else ok=false;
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
 for(unsigned i=0;i<FWM_MMIO_HIGH_PDS;i++)if(m->mmio_high_pd_pages[i])(void)record(m,m->mmio_high_pd_pages[i]);
 for(unsigned i=0;i<FWM_MAX_MMIO_BARS;i++)if(m->mmio_pt_pages[i])(void)record(m,m->mmio_pt_pages[i]);
#ifdef SYLE_M2_WINDOWS
 if(ok)wipe(&m->win_msrs,sizeof m->win_msrs);
#endif
 if(ok){m->paging_policy=0;m->startup_paging_policy=0;wipe(&m->owner,sizeof m->owner);wipe(&m->layout,sizeof m->layout);m->flash_pages=0;m->physical_bits=0;}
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

/* Only dedicated PCI apertures may acquire MMIO page tables. */
static bool mmio_range(uint64_t gpa,size_t size){
 return size&&((gpa>=UINT64_C(0x80000000)&&gpa<UINT64_C(0xfec00000)&&
                size<=UINT64_C(0xfec00000)-gpa)||pci_mmio64_range(gpa,size));
}
static uint64_t *mmio_pd(struct firmware_memory*m,uint64_t gpa,bool create){
 unsigned pi=(gpa>>30)&511;
 if(pi==3)return map(m,m->tables[3]);
 uint64_t *slot;
 if(pi==2)slot=&m->mmio_pd_page;
 else if(pi>=32&&pi<32+FWM_MMIO_HIGH_PDS)slot=&m->mmio_high_pd_pages[pi-32];
 else return 0;
 uint64_t *pdpt=map(m,m->tables[1]);if(!pdpt)return 0;
 if(*slot)return pdpt[pi]==(*slot|7u)?map(m,*slot):0;
 if(!create||pdpt[pi])return 0;
 uint64_t *pd=alloc(m,slot);if(!pd)return 0;
 pdpt[pi]=*slot|7u;return pd;
}
static bool mmio_overlap(const struct firmware_memory*m,unsigned slot,uint64_t gpa,size_t size){
 for(unsigned i=0;i<FWM_MAX_MMIO_BARS;i++){
  const struct fwm_mmio_bar*b=&m->mmio_bars[i];
  if(i!=slot&&b->size&&gpa<b->gpa+b->size&&b->gpa<gpa+size)return true;
 }
 return false;
}
bool fwm_unmap_mmio_bar(struct firmware_memory*m,unsigned slot){
 if(!m||!m->prepared||m->quarantined||slot>=FWM_MAX_MMIO_BARS)return false;
 struct fwm_mmio_bar*b=&m->mmio_bars[slot];
 if(!b->size)return true;
 size_t step=b->large?0x200000u:PAGE;
 for(size_t off=0;off<b->size;off+=step){
  uint64_t gpa=b->gpa+off;
  unsigned di=(gpa>>21)&511;
  uint64_t*pd=mmio_pd(m,gpa,false);if(!pd)return false;
  if(b->large)pd[di]=0;
  else{
   if(!pd[di]||(pd[di]&128))return false;
   uint64_t*pt=map(m,pd[di]&~UINT64_C(4095));if(!pt)return false;
   pt[(gpa>>12)&511]=0;
  }
 }
 *b=(struct fwm_mmio_bar){0};return true;
}

bool fwm_map_mmio_bar_filtered(struct firmware_memory*m,unsigned slot,uint64_t gpa,uint64_t hpa,size_t size,
                             const struct fwm_mmio_hole holes[2]){
 if(!m||!m->prepared||m->quarantined||slot>=FWM_MAX_MMIO_BARS||!size||(size&(PAGE-1))||size>0x200000u)return false;
 if((gpa&(PAGE-1))||(hpa&(PAGE-1))||!mmio_range(gpa,size))return false;
 if(hpa>=(UINT64_C(1)<<m->physical_bits)||size>(UINT64_C(1)<<m->physical_bits)-hpa)return false;
 if((gpa>>21)!=((gpa+size-1)>>21)||mmio_overlap(m,slot,gpa,size))return false;
 for(unsigned i=0;holes&&i<2;i++)if(holes[i].size&&
    (holes[i].offset>=size||holes[i].size>size-holes[i].offset))return false;
 uint64_t*pd=mmio_pd(m,gpa,true);if(!pd)return false;
 unsigned di=(gpa>>21)&511;
 if(pd[di]&128)return false;
 uint64_t*pt;
 if(pd[di])pt=map(m,pd[di]&~UINT64_C(4095));
 else{
  if(m->mmio_pt_count>=FWM_MAX_MMIO_BARS)return false;
  /* Track even a failed allocation until release; do not overwrite its token. */
  unsigned index=m->mmio_pt_count++;
  pt=alloc(m,&m->mmio_pt_pages[index]);if(!pt)return false;
  pd[di]=m->mmio_pt_pages[index]|7u;
 }
 if(!pt)return false;
 unsigned ti=(gpa>>12)&511,pages=size/PAGE;
 const struct fwm_mmio_bar*old=&m->mmio_bars[slot];
 for(unsigned i=0;i<pages;i++)if(pt[ti+i]){
  uint64_t a=gpa+(uint64_t)i*PAGE;
  if(!old->size||old->large||a<old->gpa||a-old->gpa>=old->size)return false;
 }
 if(!fwm_unmap_mmio_bar(m,slot))return false;
 for(unsigned i=0;i<pages;i++){
  uint64_t off=(uint64_t)i*PAGE;bool trapped=false;
  for(unsigned j=0;holes&&j<2;j++)if(holes[j].size&&
      off<holes[j].offset+holes[j].size&&holes[j].offset<off+PAGE)trapped=true;
  pt[ti+i]=trapped?0:(hpa+off)|3u; /* RW, UC, NX; MSI-X pages remain absent. */
 }
 m->mmio_bars[slot]=(struct fwm_mmio_bar){.gpa=gpa,.hpa=hpa,.size=size,.large=false};
 return true;
}
bool fwm_map_mmio_bar(struct firmware_memory*m,unsigned slot,uint64_t gpa,uint64_t hpa,size_t size){
 return fwm_map_mmio_bar_filtered(m,slot,gpa,hpa,size,0);
}

bool fwm_map_mmio_bar_large(struct firmware_memory*m,unsigned slot,uint64_t gpa,uint64_t hpa,size_t size,bool wc){
 const uint64_t LARGE=UINT64_C(0x200000);
 if(!m||!m->prepared||m->quarantined||slot>=FWM_MAX_MMIO_BARS||!size||(size&(LARGE-1)))return false;
 if((gpa&(LARGE-1))||(hpa&(LARGE-1))||!mmio_range(gpa,size))return false;
 if(hpa>=(UINT64_C(1)<<m->physical_bits)||size>(UINT64_C(1)<<m->physical_bits)-hpa||
    mmio_overlap(m,slot,gpa,size))return false;
 const struct fwm_mmio_bar*old=&m->mmio_bars[slot];
 for(size_t off=0;off<size;off+=LARGE){
  uint64_t a=gpa+off,*pd=mmio_pd(m,a,true);if(!pd)return false;
  if(pd[(a>>21)&511]&&(!old->large||a<old->gpa||a-old->gpa>=old->size))return false;
 }
 if(!fwm_unmap_mmio_bar(m,slot))return false;
 for(size_t off=0;off<size;off+=LARGE){
  uint64_t a=gpa+off,*pd=mmio_pd(m,a,false);if(!pd)return false;
  pd[(a>>21)&511]=(hpa+off)|128u|(wc?8u:0u)|3u;
 }
 m->mmio_bars[slot]=(struct fwm_mmio_bar){.gpa=gpa,.hpa=hpa,.size=size,.large=true};
 return true;
}
