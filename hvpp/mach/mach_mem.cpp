#include "mach_mem.hpp"

extern "C" {
    #include "../../hv/firmware_memory.h"
}

namespace {
    bool record_empty(const firmware_memory &memory) noexcept {
        if (memory.address_space.context || memory.address_space.map_bar || memory.address_space.unmap_bar ||
            memory.address_space.update_types)
            return false;
        if (memory.paging_policy || memory.startup_paging_policy || memory.prepared || memory.quarantined ||
            memory.eptp || memory.rejected_token || memory.mmio_pd_page || memory.mmio_pt_count || memory.flash_pages ||
            memory.physical_bits || memory.owner.context || memory.owner.allocate || memory.owner.release ||
            memory.owner.map || memory.owner.writeback)
            return false;
        for (unsigned i = 0; i < FWM_RAM_PAGES; ++i)
            if (memory.ram[i])
                return false;
        for (unsigned i = 0; i < FWM_FLASH_PAGES; ++i)
            if (memory.flash[i])
                return false;
        for (unsigned i = 0; i < FWM_TABLE_PAGES; ++i)
            if (memory.tables[i])
                return false;
        for (unsigned i = 0; i < FWM_HASH_SLOTS; ++i)
            if (memory.owned_hash[i])
                return false;
        for (unsigned i = 0; i < FWM_MMIO_HIGH_PDS; ++i)
            if (memory.mmio_high_pd_pages[i])
                return false;
        for (unsigned i = 0; i < FWM_MAX_MMIO_BARS; ++i)
            if (memory.mmio_pt_pages[i] || memory.mmio_bars[i].size)
                return false;
        return true;
    }

}  // namespace

namespace syle::mach::detail {
    mach_mem::mach_mem(firmware_memory &record, const fwm_cpp_lifecycle_ops &ops) noexcept
        : _record(record),
          _ops(ops),
          _coord({this, ops.context,
                  [](void *ctx) {
                      auto &self = *static_cast<mach_mem *>(ctx);
                      return self._ops.can_release(self._ops.context, &self._record);
                  },
                  [](void *ctx) {
                      auto &self = *static_cast<mach_mem *>(ctx);
                      return self._ops.can_retain(self._ops.context, &self._record);
                  }}),
          _physical({&record,
                     [](void *ctx) {
                         return record_empty(*static_cast<firmware_memory *>(ctx));
                     },
                     [](void *ctx) {
                         return static_cast<firmware_memory *>(ctx)->prepared;
                     },
                     [](void *ctx) {
                         return static_cast<firmware_memory *>(ctx)->quarantined;
                     },
                     [](void *ctx) {
                         return fwm_release(static_cast<firmware_memory *>(ctx));
                     }},
                    _coord) {}

    bool mach_mem::accepts(const firmware_memory &record) noexcept {
        return record_empty(record);
    }

    bool mach_mem::matches(const fwm_cpp_lifecycle_ops &ops) const noexcept {
        return _ops.context == ops.context && _ops.can_release == ops.can_release &&
               _ops.can_retain == ops.can_retain && _ops.quiescent == ops.quiescent &&
               _ops.invalidate == ops.invalidate;
    }

    bool mach_mem::open(const sg_memory_ops &ops, const void *code, size_t code_size, const void *vars,
                                     size_t vars_size, unsigned bits) noexcept {
        struct request {
                firmware_memory *record;
                const sg_memory_ops *ops;
                const void *code;
                size_t code_size;
                const void *vars;
                size_t vars_size;
                unsigned bits;
        };

        request req{&_record, &ops, code, code_size, vars, vars_size, bits};
        return _physical.open(
            [](void *ctx) {
                auto &r = *static_cast<request *>(ctx);
                return fwm_prepare_backing(r.record, r.ops, r.code, r.code_size, r.vars, r.vars_size, r.bits);
            },
            &req);
    }

    bool mach_mem::warm_reset(const uint8_t *code, size_t bytes) noexcept {
        if (!fwm_warm_reset_supported()) {
            return false;
        }
        struct request {
            firmware_memory *record;
            const uint8_t *code;
            size_t bytes;
        } req{&_record, code, bytes};

        return _physical.reinitialize(
            [](void *ctx) {
                auto &r = *static_cast<request *>(ctx);
                return fwm_warm_reset(r.record, r.code, r.bytes);
            },
            &req);
    }

    fwm_cpp_info mach_mem::query() const noexcept {
        const auto status = _physical.query();
        fwm_cpp_phase phase = fwm_cpp_failed;
        switch (status.phase) {
            case memory_phase::empty:
                phase = fwm_cpp_empty;
                break;
            case memory_phase::opening:
                phase = fwm_cpp_opening;
                break;
            case memory_phase::ready:
                phase = fwm_cpp_ready;
                break;
            case memory_phase::published:
                phase = fwm_cpp_published;
                break;
            case memory_phase::retained:
                phase = fwm_cpp_retained;
                break;
            case memory_phase::closing:
                phase = fwm_cpp_closing;
                break;
            case memory_phase::closed:
                phase = fwm_cpp_closed;
                break;
            case memory_phase::failed:
                phase = fwm_cpp_failed;
                break;
            case memory_phase::quarantined:
                phase = fwm_cpp_quarantined;
                break;
        }
        return {phase, status.generation, status.published, status.provider, status.machine};
    }
}  // namespace syle::mach::detail

#include "mach_mem_backing.h"

extern "C" {
#include "../../hv/firmware_memory.h"
#include "../../hv/pci_mmio_window.h"
}
#include "../hv/page_resources.h"
#define PAGE UINT64_C(4096)
static_assert(FWM_RAM_PAGES%512u==0&&FWM_RAM_SIZE<=UINT64_C(0x40000000),"low EPT layout");
static_assert(FWM_RAM_PAGES+FWM_FLASH_PAGES+FWM_TABLE_PAGES<FWM_HASH_SLOTS,"owned set capacity");
static void wipe(void*p,size_t n){auto *b=static_cast<unsigned char *>(p);while(n--)*b++=0;}
static void bytes(void*d,const void*s,size_t n){auto *a=static_cast<unsigned char *>(d);const auto *b=static_cast<const unsigned char *>(s);while(n--)*a++=*b++;}
bool fwm_owned_page(const struct firmware_memory*m,uint64_t p){
 return m&&hv_page_contains(m->owned_hash,FWM_HASH_BITS,p);
}
static bool record(struct firmware_memory*m,uint64_t p){
 return hv_page_record(m->owned_hash,FWM_HASH_BITS,p);
}
static bool fresh(const struct firmware_memory*m){
 if(m->address_space.context||m->address_space.map_bar||m->address_space.unmap_bar||m->address_space.update_types)return false;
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
 return hv_page_map(&m->owner,p);
}
static void*alloc(struct firmware_memory*m,uint64_t*slot){
 return hv_page_allocate(&m->owner,m->physical_bits,m->owned_hash,FWM_HASH_BITS,
                         &m->quarantined,&m->rejected_token,slot);
}
/* The platform chooses storage placement; the generic EPT walker owns every
 * table link, leaf encoding and split. Existing token arrays remain the sole
 * release inventory until the old runner is retired. */
static uint64_t*ept_map_page(void*context,uint64_t page){return static_cast<uint64_t *>(map(static_cast<firmware_memory *>(context),page));}
static bool ept_owns_page(void*context,uint64_t page){return fwm_owned_page(static_cast<const firmware_memory *>(context),page);}
static uint64_t ept_allocate_table(void*context,unsigned level,uint64_t gpa){
 auto *m=static_cast<firmware_memory *>(context);
 if(level==4)return m->tables[0];
 if(level==3)return m->tables[1];
 unsigned pi=(unsigned)(gpa>>30);
 if(level==2){
  if(pi==0)return m->tables[2];
  if(pi==3)return m->tables[3];
  if(pi>=4&&pi<4+FWM_HIGH_GIB)return m->tables[FWM_FLASH_TABLE_START+2+pi-4];
  uint64_t*slot=0;
  if(pi==2)slot=&m->mmio_pd_page;
  else if(pi>=32&&pi<32+FWM_MMIO_HIGH_PDS)slot=&m->mmio_high_pd_pages[pi-32];
  if(!slot||*slot)return 0;
  return alloc(m,slot)?*slot:0;
 }
 if(level==1){
  if(fwm_ram_range(gpa,4096))return m->tables[4+fwm_ram_index(gpa)/512];
  if(gpa>=UINT64_C(0xffc00000)&&gpa<FWL_TOP)
   return m->tables[FWM_FLASH_TABLE_START+((gpa-0xffc00000u)>>21)];
  if(m->mmio_pt_count>=FWM_MAX_MMIO_BARS)return 0;
  uint64_t*slot=&m->mmio_pt_pages[m->mmio_pt_count++];
  return alloc(m,slot)?*slot:0;
 }
 return 0;
}
struct hv_ept_pages fwm_table_pages(struct firmware_memory*m){
 return hv_ept_pages{m,ept_allocate_table,ept_map_page,ept_owns_page};
}
static struct hv_ept_view ept_view(struct firmware_memory*m){
 return hv_ept_view{{m,ept_allocate_table,ept_map_page,ept_owns_page},m->tables[0],m->physical_bits,true};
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
  m->mmio_bars[i]={};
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
 if(ok)fwm_wipe_profile_extras(m);
 if(ok){m->address_space={};m->paging_policy=0;m->startup_paging_policy=0;wipe(&m->owner,sizeof m->owner);wipe(&m->layout,sizeof m->layout);m->flash_pages=0;m->physical_bits=0;}
 return ok;
}
static bool ram_copy(struct firmware_memory*m,uint64_t a,void*buffer,size_t n,bool write){
 if(!m||!m->prepared||m->quarantined||!buffer||!fwm_ram_range(a,n))return false;
 auto *b=static_cast<unsigned char *>(buffer);
 while(n){unsigned off=a&(PAGE-1);size_t k=PAGE-off;if(k>n)k=n;
  auto *p=static_cast<unsigned char *>(map(m,m->ram[fwm_ram_index(a)]));if(!p)return false;
  if(write)bytes(p+off,b,k);else bytes(b,p+off,k);
  a+=k;b+=k;n-=k;
 }return true;
}
bool fwm_read_ram(struct firmware_memory*m,uint64_t a,void*b,size_t n){return ram_copy(m,a,b,n,false);}
bool fwm_write_ram(struct firmware_memory*m,uint64_t a,const void*b,size_t n){return ram_copy(m,a,const_cast<void *>(b),n,true);}
bool fwm_prepare_backing(struct firmware_memory*m,const struct sg_memory_ops*o,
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
  if(off<r->vars_size)bytes(v,static_cast<const unsigned char *>(vars)+off,PAGE);
  else bytes(v,static_cast<const unsigned char *>(code)+off-r->vars_size,PAGE);
 }
 for(unsigned i=0;i<FWM_TABLE_PAGES;i++)if(!alloc(m,&m->tables[i]))goto fail;
 m->prepared=true;return true;
fail:
 (void)fwm_release(m);return false;
}
bool fwm_prepare(struct firmware_memory*m,const struct sg_memory_ops*o,
 const void*code,size_t code_size,const void*vars,size_t vars_size,unsigned physical_bits){
 if(!fwm_prepare_backing(m,o,code,code_size,vars,vars_size,physical_bits))return false;
 const struct fwl_plan p=m->layout;
 struct hv_ept_view ept=ept_view(m);
 for(unsigned i=0;i<FWM_RAM_PAGES;i++){
  uint64_t gpa=fwm_page_gpa(i);
  if(hv_ept_map(&ept,gpa,m->ram[i],PAGE,7,fwm_leaf_type(m,gpa)>>3,false)!=HV_EPT_OK)goto fail;
 }
 for(unsigned i=0;i<m->flash_pages;i++){
  uint64_t gpa=p.vars.base+(uint64_t)i*PAGE;
  if(hv_ept_map(&ept,gpa,m->flash[i],PAGE,gpa<p.code.base?1:5,fwm_leaf_type(m,gpa)>>3,false)!=HV_EPT_OK)goto fail;
 }
 m->eptp=m->tables[0]|0x1e;m->prepared=true;return true;
fail:
 (void)fwm_release(m);return false;
}

/* All guest vCPUs must be stopped. Keep identity and permissions exact and
 * require single-context INVEPT before the next entry. */
bool fwm_warm_reset(struct firmware_memory *m,const uint8_t *code,size_t size){
 if(!fwm_warm_reset_supported()||!m||!m->prepared||m->quarantined||!code||size!=m->layout.code.size)return false;
 for(unsigned i=0;i<FWM_RAM_PAGES;i++){
  void *page=map(m,m->ram[i]);if(!page)return false;
  wipe(page,PAGE);
 }
 unsigned vars_pages=m->layout.vars.size/PAGE;
 for(unsigned i=vars_pages;i<m->flash_pages;i++){
  void *page=map(m,m->flash[i]);if(!page)return false;
  bytes(page,code+(i-vars_pages)*PAGE,PAGE);
 }
 fwm_wipe_profile_extras(m);
 return fwm_update_ram_types(m);
}
bool fwm_update_ram_types(struct firmware_memory*m){
 if(!m->prepared||m->quarantined)return false;
 if(m->address_space.update_types)return m->address_space.update_types(m->address_space.context);
 struct hv_ept_view ept=ept_view(m);struct hv_ept_mapping current;
 for(unsigned i=0;i<FWM_RAM_PAGES;i++){
  uint64_t gpa=fwm_page_gpa(i);
  if(hv_ept_query(&ept,gpa,&current)!=HV_EPT_OK||current.hpa!=m->ram[i]||current.permissions!=7||
     hv_ept_retype(&ept,gpa,PAGE,fwm_leaf_type(m,gpa)>>3)!=HV_EPT_OK)return false;
 }
 for(unsigned i=0;i<m->flash_pages;i++){
  uint64_t gpa=m->layout.vars.base+(uint64_t)i*PAGE;
  unsigned permissions=gpa<m->layout.code.base?1:5;
  if(hv_ept_query(&ept,gpa,&current)!=HV_EPT_OK||current.hpa!=m->flash[i]||current.permissions!=permissions||
     hv_ept_retype(&ept,gpa,PAGE,fwm_leaf_type(m,gpa)>>3)!=HV_EPT_OK)return false;
 }

 return true;
}

/* Only dedicated PCI apertures may acquire MMIO page tables. */
static bool mmio_range(uint64_t gpa,size_t size){
 return size&&((gpa>=UINT64_C(0x80000000)&&gpa<UINT64_C(0xfec00000)&&
                size<=UINT64_C(0xfec00000)-gpa)||pci_mmio64_range(gpa,size));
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
 if(m->address_space.unmap_bar)return m->address_space.unmap_bar(m->address_space.context,slot);
 struct hv_ept_view ept=ept_view(m);
 for(size_t off=0;off<b->size;){
  uint64_t gpa=b->gpa+off;struct hv_ept_mapping current;
  enum hv_ept_result result=hv_ept_query(&ept,gpa,&current);
  if(result==HV_EPT_ABSENT){off+=PAGE;continue;} /* Trapped device pages. */
  if(result!=HV_EPT_OK)return false;
  size_t step=PAGE;
  if(current.page_shift==21&&!(gpa&0x1fffff)&&b->size-off>=0x200000)step=0x200000;
  if(hv_ept_unmap(&ept,gpa,step)!=HV_EPT_OK)return false;
  off+=step;
 }
 *b={};return true;
}

bool fwm_map_mmio_bar_filtered(struct firmware_memory*m,unsigned slot,uint64_t gpa,uint64_t hpa,size_t size,
                             const struct fwm_mmio_hole holes[2]){
 if(!m||!m->prepared||m->quarantined||slot>=FWM_MAX_MMIO_BARS||!size||(size&(PAGE-1))||size>0x200000u)return false;
 if((gpa&(PAGE-1))||(hpa&(PAGE-1))||!mmio_range(gpa,size))return false;
 if(hpa>=(UINT64_C(1)<<m->physical_bits)||size>(UINT64_C(1)<<m->physical_bits)-hpa)return false;
 if((gpa>>21)!=((gpa+size-1)>>21)||mmio_overlap(m,slot,gpa,size))return false;
 for(unsigned i=0;holes&&i<2;i++)if(holes[i].size&&
    (holes[i].offset>=size||holes[i].size>size-holes[i].offset))return false;
 if(m->address_space.map_bar)return m->address_space.map_bar(m->address_space.context,slot,gpa,hpa,size,holes,false,false);
 struct hv_ept_view ept=ept_view(m);
 const struct fwm_mmio_bar*old=&m->mmio_bars[slot];
 unsigned pages=size/PAGE;
 for(unsigned i=0;i<pages;i++){
  uint64_t a=gpa+(uint64_t)i*PAGE;struct hv_ept_mapping current;
  enum hv_ept_result result=hv_ept_query(&ept,a,&current);
  if(result==HV_EPT_OK){
   if(!old->size||old->large||a<old->gpa||a-old->gpa>=old->size)return false;
  }else if(result!=HV_EPT_ABSENT)return false;
 }
 if(!fwm_unmap_mmio_bar(m,slot))return false;
 for(unsigned i=0;i<pages;i++){
  uint64_t off=(uint64_t)i*PAGE;bool trapped=false;
  for(unsigned j=0;holes&&j<2;j++)if(holes[j].size&&
      off<holes[j].offset+holes[j].size&&holes[j].offset<off+PAGE)trapped=true;
  if(!trapped&&hv_ept_map(&ept,gpa+off,hpa+off,PAGE,3,0,false)!=HV_EPT_OK)return false;
 }
 m->mmio_bars[slot]={.gpa=gpa,.hpa=hpa,.size=size,.large=false};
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
 if(m->address_space.map_bar)return m->address_space.map_bar(m->address_space.context,slot,gpa,hpa,size,0,true,wc);
 const struct fwm_mmio_bar*old=&m->mmio_bars[slot];
 struct hv_ept_view ept=ept_view(m);
 for(size_t off=0;off<size;off+=PAGE){
  uint64_t a=gpa+off;struct hv_ept_mapping current;
  enum hv_ept_result result=hv_ept_query(&ept,a,&current);
  if(result==HV_EPT_OK){
   if(!old->large||a<old->gpa||a-old->gpa>=old->size)return false;
  }else if(result!=HV_EPT_ABSENT)return false;
 }
 if(!fwm_unmap_mmio_bar(m,slot))return false;
 if(hv_ept_map(&ept,gpa,hpa,size,3,wc?1:0,true)!=HV_EPT_OK)return false;
 m->mmio_bars[slot]={.gpa=gpa,.hpa=hpa,.size=size,.large=true};
 return true;
}
