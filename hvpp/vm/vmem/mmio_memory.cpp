#include "mmio_memory.hpp"
#include "../../../hv/firmware_cpu_mode.h"
#include "../../../hv/mach_profile.h"
#include "../../../hv/pci_mmio_window.h"

static bool canonical(uint64_t x){return (x>>47)==0||(x>>47)==0x1ffff;}
static struct fmm_paging_policy paging_policy(const struct fmm_memory*m){
 if(m->paging_policy)return *m->paging_policy;
 const struct fmm_paging_policy *policy=m->ap_startup_cache_state?
  m->memory->startup_paging_policy:m->memory->paging_policy;
 if(policy)return *policy;
 return fmm_profile_policy(m->ap_startup_cache_state);
}
static bool mode(const struct fmm_memory*m){
 if(!m||!m->memory||!m->memory->prepared||m->memory->quarantined||!m->memory->owner.map)return false;
 struct fmm_paging_policy policy=paging_policy(m);
 return x86_paging_mode_allowed(&policy.mode,m->cr0,m->cr3,m->cr4,m->efer,
                                m->cs_base,m->cs_selector,m->cs_ar);
}
static bool read64(const struct fmm_memory*m,uint64_t p,uint64_t*out){
 if(m->nested_ram&&!m->nested_ram(p,1,&p))return false;
 if(!fwm_ram_range(p,8))return false;
 if(!fwm_owned_page(m->memory,m->memory->ram[fwm_ram_index(p)]))return false;
 uint8_t b[8];if(!fwm_read_ram(m->memory,p,b,8))return false;
 uint64_t v=0;for(unsigned i=0;i<8;i++)v|=(uint64_t)b[i]<<(i*8);*out=v;return true;
}
struct page_update {uint64_t slot,before,bits;};
struct walk_update {struct page_update entries[4];unsigned count;};
static bool walk(const struct fmm_memory*m,uint64_t va,enum fmm_access access,
 uint64_t*out,uint64_t *attributes,struct walk_update *update){
 if(!out||!mode(m)||!canonical(va)||access>FMM_EXEC||(int)access<0)return false;
 if(x86_flat_user32_cs(m->cs_selector,m->cs_ar)&&va>UINT32_MAX)return false;
 struct fmm_paging_policy policy=paging_policy(m);
 uint64_t table=m->cr3&policy.mode.page_mask;bool rw=true,user=true;
 bool nx=false;
 for(unsigned level=0;level<4;level++){
  if(!m->nested_ram&&!fwm_ram_range(table,4096))return false;
  unsigned shift=39-9*level;uint64_t e;
  uint64_t slot=table+((va>>shift)&511)*8;
  if(!read64(m,slot,&e))return false;
  bool huge=(e&128)&&level==2;
  bool leaf=level==3||huge;
  if(!(e&1)||(!(e&32)&&!update)||
     (e&policy.reserved_entry_bits))return false;
  if((e>>63)&&(!(m->efer&0x800)||access==FMM_EXEC))return false;
  nx=nx||!!(e>>63);
  rw=rw&&!!(e&2);user=user&&!!(e&4);
  if((m->cs_selector&3)==3&&!user)return false;
  if(access==FMM_WRITE&&!rw&&(m->cr0&(1u<<16)))return false;
  if((e&128)&&level<2)return false;
  if(update){
   if(update->count>=4)return false;
   update->entries[update->count++]=page_update{slot,e,32u|(leaf&&access==FMM_WRITE?64u:0u)};
  }
  if(leaf){
   if(access==FMM_WRITE&&!(e&64)&&!update)return false;
   uint64_t mask=huge?UINT64_C(0x1fffff):4095;
   if(huge&&(e&UINT64_C(0x1fe000)))return false;
   *out=(e&policy.mode.page_mask&~mask)|(va&mask);if(attributes){
    *attributes=(rw?0x400:0)|(user?0x200:0);
    if(nx)*attributes|=0x800;
   }
   return true;
  }
  table=e&policy.mode.page_mask;
 }
 return false;
}
static bool translate(const struct fmm_memory*m,uint64_t va,enum fmm_access access,uint64_t*out,uint64_t *attrs){
 return walk(m,va,access,out,attrs,0);
}
bool fmm_translate(const struct fmm_memory*m,uint64_t va,enum fmm_access access,uint64_t*out){
 return translate(m,va,access,out,0);
}
/* Only translate trusted region metadata to an owned token, never cast a GPA.
 * Caller freezes memory ownership and page tables while this operation runs. */
static bool instruction_byte(const struct fmm_memory*m,uint64_t p,uint8_t*out){
 struct firmware_memory*f=m->memory;
 if(fwm_ram_range(p,1)){
  return fwm_owned_page(f,f->ram[fwm_ram_index(p)])&&fwm_read_ram(f,p,out,1);
 }
 const struct fwl_region*c=&f->layout.code;
 if(c->kind!=FWL_ROM_CODE||!c->read||!c->execute||c->write||
    !fwl_contains(c,p,1)||c->base<f->layout.vars.base)return false;
 uint64_t i=(p-f->layout.vars.base)/4096;
 if(i>=f->flash_pages||i>=FWM_FLASH_PAGES||!fwm_owned_page(f,f->flash[i]))return false;
 const auto *v=static_cast<const uint8_t *>(f->owner.map(f->owner.context,f->flash[i]));
 if(!v||((uintptr_t)v&4095))return false;
 *out=v[p&4095];return true;
}
size_t fmm_fetch(const struct fmm_memory*m,uint64_t rip,uint8_t b[15]){
 if(!b)return 0;
 size_t n=0;
 while(n<15 && rip<=UINT64_MAX-n){
  uint64_t p;
  if(!fmm_translate(m,rip+n,FMM_EXEC,&p))break;
  size_t count=4096-(p&4095);
  if(count>15-n)count=15-n;
  if(m->nested_ram&&(!m->nested_ram(p,4,&p)||!fwm_ram_range(p,count)))break;
  if(fwm_ram_range(p,1)){
   if(!fwm_owned_page(m->memory,m->memory->ram[fwm_ram_index(p)])||
      !fwm_read_ram(m->memory,p,b+n,count))break;
   n+=count;
  }else{
   for(size_t i=0;i<count;i++){
    if(!instruction_byte(m,p+i,&b[n]))return n;
    n++;
   }
  }
 }
 return n;
}
static bool validate_device(const struct fmm_memory*m,uint64_t va,unsigned width,bool write,
 uint32_t reason,uint64_t q,uint64_t gla,uint64_t gpa,uint32_t vector,uint64_t base,uint64_t size,struct walk_update *update){
 const uint64_t access_bits=0xe00, allowed_bits=0xc00;
 if(!mode(m))return false;
 bool device_range=base>=FWM_RAM_SIZE && base<UINT64_C(0x100000000) &&
    size<=UINT64_C(0x100000000)-base && base<m->memory->layout.vars.base &&
    size<=m->memory->layout.vars.base-base;
 device_range=device_range||(fmm_profile_allow_mmio64()&&pci_mmio64_range(base,size));
 if(!device_range||
    reason!=48||vector||(q&~allowed_bits)!=(write?UINT64_C(0x182):UINT64_C(0x181))||va!=gla||
    (width!=1&&width!=2&&width!=4&&width!=8)||!size||base>UINT64_MAX-(size-1)||
    gpa<base||gpa-base>=size||size-(gpa-base)<width||va>UINT64_MAX-(width-1)||
    (va&4095)+width>4096||gpa>UINT64_MAX-(width-1))return false;
 /* The width check above keeps the complete access within one page. */
 uint64_t p,attributes=0;
 if(!walk(m,va,write?FMM_WRITE:FMM_READ,&p,&attributes,update)||p!=gpa)return false;
 return (q&access_bits)==(m->advanced_ept_info?attributes:0);
}

bool fmm_validate(const struct fmm_memory*m,uint64_t va,unsigned width,bool write,
 uint32_t reason,uint64_t q,uint64_t gla,uint64_t gpa,uint32_t vector,uint64_t base,uint64_t size){
 return validate_device(m,va,width,write,reason,q,gla,gpa,vector,base,size,0);
}
/* Validate every target before changing any entry. Exit coordination keeps
 * guest page tables stable; OR preserves existing bits and recursive aliases. */
static bool commit_walk(const struct fmm_memory *m,const struct walk_update *update,
 bool (*translate_slot)(uint64_t,unsigned,uint64_t *)){
 uint64_t *targets[4]{};
 for(unsigned i=0;i<update->count;i++){
  const struct page_update *u=&update->entries[i];
  if((u->before&u->bits)==u->bits)continue;
  uint64_t slot=u->slot;
  if(translate_slot&&!translate_slot(slot,2,&slot))return false;
  if((slot&7)||!fwm_ram_range(slot,8))return false;
  uint64_t token=m->memory->ram[fwm_ram_index(slot)];
  if(!fwm_owned_page(m->memory,token))return false;
  auto *page=static_cast<uint8_t *>(m->memory->owner.map(m->memory->owner.context,token));
  if(!page||((uintptr_t)page&4095))return false;
  targets[i]=(uint64_t *)(page+(slot&4095));
  if(__atomic_load_n(targets[i],__ATOMIC_ACQUIRE)!=u->before)return false;
 }
 for(unsigned i=0;i<update->count;i++)
  if(targets[i])__atomic_fetch_or(targets[i],update->entries[i].bits,__ATOMIC_ACQ_REL);
 return true;
}
bool fmm_prepare_ram_operand(const struct fmm_memory *m,uint64_t va,unsigned width,bool write,uint8_t **out){
 if(!m||!out||m->nested_ram||(width!=1&&width!=2&&width!=4&&width!=8)||
    (va&4095)+width>4096)return false;
 struct walk_update update{};uint64_t pa;
 if(!walk(m,va,write?FMM_WRITE:FMM_READ,&pa,0,&update)||!fwm_ram_range(pa,width))return false;
 uint64_t token=m->memory->ram[fwm_ram_index(pa)];
 if(!fwm_owned_page(m->memory,token))return false;
 auto *page=static_cast<uint8_t *>(m->memory->owner.map(m->memory->owner.context,token));
 if(!page||((uintptr_t)page&4095)||!commit_walk(m,&update,0))return false;
 *out=page+(pa&4095);return true;
}
bool fmm_nested_device_access(const struct fmm_memory *m,uint64_t va,unsigned width,bool write,
 uint64_t q,uint64_t gla,uint64_t gpa){
 uint64_t pa,attrs=0;
 struct walk_update leaf{};
 if(!m||!m->nested_ram||(width!=4&&width!=8)||(gpa&(width-1))||(va&4095)+width>4096||va!=gla||
    (q&~UINT64_C(0xc00))!=(write?0x182u:0x181u)||
    !walk(m,va,write?FMM_WRITE:FMM_READ,&pa,&attrs,&leaf)||pa!=gpa)return false;
 if((q&0xe00)!=(m->advanced_ept_info?attrs:0))return false;
 return commit_walk(m,&leaf,m->nested_ram);
}
/* A device EPT exit may precede the CPU's A/D update. The request fits
 * one page; callers serialize guest execution during validation and commit. */
bool fmm_device_access(const struct fmm_memory*m,uint64_t va,unsigned width,bool write,
 uint32_t reason,uint64_t q,uint64_t gla,uint64_t gpa,uint32_t vector,uint64_t base){
 struct walk_update leaf{};
 if(!m||m->nested_ram)return false;
 if(!validate_device(m,va,width,write,reason,q,gla,gpa,vector,base,4096,&leaf))return false;
 return commit_walk(m,&leaf,0);
}

/* Separate immutable VARS path: never relax the device-hole validator. */
static bool vars_token(const struct firmware_memory*f,uint64_t gpa,uint64_t*out){
 if(!f||!f->prepared||f->quarantined||!f->owner.map||!out||
 f->layout.ram.base||f->layout.ram.size!=FWM_RAM_SIZE||
 f->layout.vars.base!=UINT64_C(0xffc00000)||f->layout.vars.size!=540672||
 f->layout.code.base!=UINT64_C(0xffc84000)||f->layout.code.size!=3653632||
 f->flash_pages!=1024||f->layout.vars.kind!=FWL_FLASH_VARS||!f->layout.vars.read||f->layout.vars.write||f->layout.vars.execute||
 !fwl_contains(&f->layout.vars,gpa,1)||gpa<UINT64_C(0xffc00000)||gpa>=FWL_TOP||
 (f->layout.vars.base&4095)||f->flash_pages>FWM_FLASH_PAGES||f->eptp!=(f->tables[0]|0x1e))return false;
 uint64_t index=(gpa-f->layout.vars.base)/4096;if(index>=f->flash_pages)return false;
 uint64_t token=f->flash[index];if(!fwm_owned_page(f,token))return false;
 for(unsigned i=0;i<FWM_RAM_PAGES;i++)if(f->ram[i]==token)return false;
 for(unsigned i=0;i<FWM_FLASH_PAGES;i++)if(i!=index&&f->flash[i]==token)return false;
 for(unsigned i=0;i<FWM_TABLE_PAGES;i++)if(f->tables[i]==token)return false;
 /* This builder uses a fixed four-level topology for the last4MiB. Verify
  * actual links/permissions, not merely the intended region metadata. */
 unsigned slots[]={0,1,3,static_cast<unsigned>(FWM_FLASH_TABLE_START+((gpa-UINT64_C(0xffc00000))>>21))};
 unsigned shifts[]={39,30,21,12};
 for(unsigned level=0;level<4;level++){
  uint64_t pa=f->tables[slots[level]];if(!fwm_owned_page(f,pa))return false;
  for(unsigned earlier=0;earlier<level;earlier++)if(pa==f->tables[slots[earlier]])return false;
  const auto *p=static_cast<const uint8_t *>(f->owner.map(f->owner.context,pa));if(!p||((uintptr_t)p&4095))return false;
  unsigned off=(unsigned)((gpa>>shifts[level])&511)*8;uint64_t entry=0;
  for(unsigned i=0;i<8;i++)entry|=(uint64_t)p[off+i]<<(i*8);
  uint64_t expected=level==3?(token|1|fwm_leaf_type(f,gpa)):(f->tables[slots[level+1]]|7);
  if(entry!=expected)return false;
 }
 *out=token;return true;
}
bool fmm_read_vars_byte(const struct firmware_memory*f,uint64_t gpa,uint8_t*out){
 uint64_t token;if(!out||!vars_token(f,gpa,&token))return false;
 const auto *p=static_cast<const uint8_t *>(f->owner.map(f->owner.context,token));if(!p||((uintptr_t)p&4095))return false;
 *out=p[gpa&4095];return true;
}
bool fmm_validate_vars_write(const struct fmm_memory*m,uint64_t va,unsigned width,
 uint32_t reason,uint64_t q,uint64_t gla,uint64_t gpa,uint32_t vector){
 if(!mode(m)||width!=1||reason!=48||vector||va!=gla||(q&~UINT64_C(0x400))!=0x18a)return false;
 uint64_t p,attrs=0,token;
 if(!translate(m,va,FMM_WRITE,&p,&attrs)||p!=gpa||
 (m->advanced_ept_info?((q&0x600)!=attrs):!!(q&0x400)))return false;
 return vars_token(m->memory,gpa,&token);
}

/* CODE is RX, unlike the R-only VARS contract. Never use diagnostic output
 * as admission: prove the actual owned EPT chain for every transaction. */
static bool code_token(const struct firmware_memory*f,uint64_t gpa,uint64_t*out){
 if(!f||!f->prepared||f->quarantined||!f->owner.map||!out||
 f->layout.ram.base||f->layout.ram.size!=FWM_RAM_SIZE||
 f->layout.vars.base!=UINT64_C(0xffc00000)||f->layout.vars.size!=540672||
 f->layout.code.base!=UINT64_C(0xffc84000)||f->layout.code.size!=3653632||
 f->flash_pages!=1024||f->layout.code.kind!=FWL_ROM_CODE||!f->layout.code.read||f->layout.code.write||!f->layout.code.execute||
 !fwl_contains(&f->layout.code,gpa,1)||f->eptp!=(f->tables[0]|0x1e))return false;
 uint64_t index=(gpa-f->layout.vars.base)/4096;
 uint64_t token=f->flash[index];if(!fwm_owned_page(f,token))return false;
 for(unsigned i=0;i<FWM_RAM_PAGES;i++)if(f->ram[i]==token)return false;
 for(unsigned i=0;i<FWM_FLASH_PAGES;i++)if(i!=index&&f->flash[i]==token)return false;
 for(unsigned i=0;i<FWM_TABLE_PAGES;i++)if(f->tables[i]==token)return false;
 unsigned slots[]={0,1,3,static_cast<unsigned>(FWM_FLASH_TABLE_START+((gpa-UINT64_C(0xffc00000))>>21))};
 unsigned shifts[]={39,30,21,12};
 for(unsigned level=0;level<4;level++){
  uint64_t pa=f->tables[slots[level]];if(!fwm_owned_page(f,pa))return false;
  for(unsigned earlier=0;earlier<level;earlier++)if(pa==f->tables[slots[earlier]])return false;
  const auto *p=static_cast<const uint8_t *>(f->owner.map(f->owner.context,pa));if(!p||((uintptr_t)p&4095))return false;
  unsigned off=(unsigned)((gpa>>shifts[level])&511)*8;uint64_t entry=0;
  for(unsigned i=0;i<8;i++)entry|=(uint64_t)p[off+i]<<(i*8);
  uint64_t expected=level==3?(token|5|fwm_leaf_type(f,gpa)):(f->tables[slots[level+1]]|7);
  if(entry!=expected)return false;
 }
 *out=token;return true;
}
bool fmm_read_code_byte(const struct firmware_memory*f,uint64_t gpa,uint8_t*out){
 uint64_t token;if(!out||!code_token(f,gpa,&token))return false;
 const auto *p=static_cast<const uint8_t *>(f->owner.map(f->owner.context,token));if(!p||((uintptr_t)p&4095))return false;
 *out=p[gpa&4095];return true;
}
bool fmm_code_probe_candidate(const struct firmware_memory*f,uint64_t*address,uint8_t*original){
 if(!f||!address||!original)return false;
 /* Scan the first erase block; validate/map once per page, not per byte. */
 for(unsigned offset=0;offset<65536;offset+=4096){
  uint64_t gpa=UINT64_C(0xffc84000)+offset,token;
  if(!code_token(f,gpa,&token))return false;
  const auto *p=static_cast<const uint8_t *>(f->owner.map(f->owner.context,token));if(!p||((uintptr_t)p&4095))return false;
  for(unsigned i=0;i<4096;i++)if(p[i]!=0&&p[i]!=0x50&&p[i]!=0x70){
   *address=gpa+i;*original=p[i];return true;
  }
 }
 return false;
}
bool fmm_validate_code_write(const struct fmm_memory*m,uint64_t va,unsigned width,
 uint32_t reason,uint64_t q,uint64_t gla,uint64_t gpa,uint32_t vector){
 if(!mode(m)||width!=1||reason!=48||vector||va!=gla||(q&~UINT64_C(0x400))!=0x1aa)return false;
 uint64_t p,attrs=0,token;
 if(!translate(m,va,FMM_WRITE,&p,&attrs)||p!=gpa||
 (m->advanced_ept_info?((q&0x600)!=attrs):!!(q&0x400)))return false;
 return code_token(m->memory,gpa,&token);
}

/* Diagnostic duplicate of VARS admission, not an alternate execution gate.
 * Only permission bits/matches are exported, never host physical tokens. */
static void diagnose_backing(const struct firmware_memory*f,uint64_t gpa,struct fmm_vars_diagnostic*d){
 d->backing_stop=FMM_VARS_LAYOUT;
 if(!f||!f->prepared||f->quarantined||!f->owner.map||
 f->layout.ram.base||f->layout.ram.size!=FWM_RAM_SIZE||
 f->layout.vars.base!=UINT64_C(0xffc00000)||f->layout.vars.size!=540672||
 f->layout.code.base!=UINT64_C(0xffc84000)||f->layout.code.size!=3653632||f->flash_pages!=1024||
 f->layout.vars.kind!=FWL_FLASH_VARS||!f->layout.vars.read||f->layout.vars.write||f->layout.vars.execute||
 !fwl_contains(&f->layout.vars,gpa,1)||gpa<UINT64_C(0xffc00000)||gpa>=FWL_TOP||
 (f->layout.vars.base&4095)||f->eptp!=(f->tables[0]|0x1e))return;
 uint64_t index=(gpa-f->layout.vars.base)/4096;if(index>=f->flash_pages)return;
 uint64_t token=f->flash[index];d->backing_stop=FMM_VARS_OWNER;if(!fwm_owned_page(f,token))return;
 d->backing_stop=FMM_VARS_ALIAS;
 for(unsigned i=0;i<FWM_RAM_PAGES;i++)if(f->ram[i]==token)return;
 for(unsigned i=0;i<FWM_FLASH_PAGES;i++)if(i!=index&&f->flash[i]==token)return;
 for(unsigned i=0;i<FWM_TABLE_PAGES;i++)if(f->tables[i]==token)return;
 unsigned slots[]={0,1,3,static_cast<unsigned>(FWM_FLASH_TABLE_START+((gpa-UINT64_C(0xffc00000))>>21))};
 unsigned shifts[]={39,30,21,12};
 for(unsigned level=0;level<4;level++){
  uint64_t pa=f->tables[slots[level]];d->backing_stop=FMM_VARS_OWNER;if(!fwm_owned_page(f,pa))return;
  d->backing_stop=FMM_VARS_ALIAS;
  for(unsigned earlier=0;earlier<level;earlier++)if(pa==f->tables[slots[earlier]])return;
  d->backing_stop=FMM_VARS_EPT_READ;const auto *p=static_cast<const uint8_t *>(f->owner.map(f->owner.context,pa));
  if(!p||((uintptr_t)p&4095))return;
  unsigned off=(unsigned)((gpa>>shifts[level])&511)*8;uint64_t entry=0;
  for(unsigned i=0;i<8;i++)entry|=(uint64_t)p[off+i]<<(i*8);
  uint64_t expected=level==3?(token|1|fwm_leaf_type(f,gpa)):(f->tables[slots[level+1]]|7);
  d->ept_permissions[level]=(uint8_t)(entry&0xff);d->ept_matches[level]=entry==expected;d->ept_count++;
  d->backing_stop=level==3?FMM_VARS_LEAF:FMM_VARS_PARENT;if(entry!=expected)return;
 }
 d->backing_stop=FMM_VARS_VALID;
}
bool fmm_diagnose_vars_write(const struct fmm_memory*m,uint64_t va,uint64_t expected_gpa,struct fmm_vars_diagnostic*out){
 if(!out)return false;
 struct fmm_vars_diagnostic d{};
 d.mode_ok=mode(m);d.canonical=canonical(va);
 if(!d.mode_ok||!d.canonical){*out=d;return true;}
 d.read_ok=translate(m,va,FMM_READ,&d.read_gpa,&d.read_attributes);
 d.write_ok=translate(m,va,FMM_WRITE,&d.write_gpa,&d.write_attributes);
 uint64_t token;d.vars_backing_ok=vars_token(m->memory,expected_gpa,&token);
 diagnose_backing(m->memory,expected_gpa,&d);
 struct fmm_paging_policy policy=paging_policy(m);
 uint64_t table=m->cr3&policy.mode.page_mask;
 for(unsigned level=0;level<4;level++){
  if(!fwm_ram_range(table,4096)){d.stop=FMM_DIAG_TABLE_RANGE;break;}
  if(!fwm_owned_page(m->memory,m->memory->ram[fwm_ram_index(table)])){d.stop=FMM_DIAG_TABLE_OWNER;break;}
  uint64_t address=table+((va>>(39-9*level))&511)*8,e;
  if(!read64(m,address,&e)){d.stop=FMM_DIAG_TABLE_READ;break;}
  d.entries[d.count++]=fmm_walk_entry{table,address,e};
  if(!(e&1)||!(e&32)||(e&policy.reserved_entry_bits)||((e>>63)&&!(m->efer&0x800))||((e&128)&&level<2)){
   d.stop=FMM_DIAG_ENTRY_SHAPE;break;
  }
  if(level==3||((e&128)&&level==2)){
   d.stop=((level==2)&&(e&UINT64_C(0x1fe000)))?FMM_DIAG_ENTRY_SHAPE:FMM_DIAG_LEAF;break;
  }
  table=e&policy.mode.page_mask;
 }
 *out=d;return true;
}

/* Read-only CODE diagnostic; never an execution admission gate. */
static void diagnose_code_backing(const struct firmware_memory*f,uint64_t gpa,struct fmm_vars_diagnostic*d){
 d->backing_stop=FMM_VARS_LAYOUT;
 if(!f||!f->prepared||f->quarantined||!f->owner.map||
 f->layout.ram.base||f->layout.ram.size!=FWM_RAM_SIZE||
 f->layout.vars.base!=UINT64_C(0xffc00000)||f->layout.vars.size!=540672||
 f->layout.code.base!=UINT64_C(0xffc84000)||f->layout.code.size!=3653632||f->flash_pages!=1024||
 f->layout.code.kind!=FWL_ROM_CODE||!f->layout.code.read||f->layout.code.write||!f->layout.code.execute||
 !fwl_contains(&f->layout.code,gpa,1)||gpa<UINT64_C(0xffc00000)||gpa>=FWL_TOP||
 (f->layout.vars.base&4095)||f->eptp!=(f->tables[0]|0x1e))return;
 uint64_t index=(gpa-f->layout.vars.base)/4096;if(index>=f->flash_pages)return;
 uint64_t token=f->flash[index];d->backing_stop=FMM_VARS_OWNER;if(!fwm_owned_page(f,token))return;
 d->backing_stop=FMM_VARS_ALIAS;
 for(unsigned i=0;i<FWM_RAM_PAGES;i++)if(f->ram[i]==token)return;
 for(unsigned i=0;i<FWM_FLASH_PAGES;i++)if(i!=index&&f->flash[i]==token)return;
 for(unsigned i=0;i<FWM_TABLE_PAGES;i++)if(f->tables[i]==token)return;
 unsigned slots[]={0,1,3,static_cast<unsigned>(FWM_FLASH_TABLE_START+((gpa-UINT64_C(0xffc00000))>>21))};
 unsigned shifts[]={39,30,21,12};
 for(unsigned level=0;level<4;level++){
  uint64_t pa=f->tables[slots[level]];d->backing_stop=FMM_VARS_OWNER;if(!fwm_owned_page(f,pa))return;
  d->backing_stop=FMM_VARS_ALIAS;
  for(unsigned earlier=0;earlier<level;earlier++)if(pa==f->tables[slots[earlier]])return;
  d->backing_stop=FMM_VARS_EPT_READ;const auto *p=static_cast<const uint8_t *>(f->owner.map(f->owner.context,pa));
  if(!p||((uintptr_t)p&4095))return;
  unsigned off=(unsigned)((gpa>>shifts[level])&511)*8;uint64_t entry=0;
  for(unsigned i=0;i<8;i++)entry|=(uint64_t)p[off+i]<<(i*8);
  uint64_t expected=level==3?(token|5|fwm_leaf_type(f,gpa)):(f->tables[slots[level+1]]|7);
  d->ept_permissions[level]=(uint8_t)(entry&0xff);d->ept_matches[level]=entry==expected;d->ept_count++;
  d->backing_stop=level==3?FMM_VARS_LEAF:FMM_VARS_PARENT;if(entry!=expected)return;
 }
 d->backing_stop=FMM_VARS_VALID;
}
bool fmm_diagnose_code_write(const struct fmm_memory*m,uint64_t va,uint64_t gpa,
 struct fmm_code_diagnostic*out){
 if(!out)return false;
 struct fmm_code_diagnostic d{};
 if(!fmm_diagnose_vars_write(m,va,gpa,&d.walk))return false;
 /* The legacy raw-walk helper's VARS result is not a CODE claim. */
 d.walk.vars_backing_ok=false;
 d.walk.ept_count=0;
 for(unsigned i=0;i<4;i++){d.walk.ept_permissions[i]=0;d.walk.ept_matches[i]=false;}
 if(d.walk.mode_ok&&d.walk.canonical){
  diagnose_code_backing(m->memory,gpa,&d.walk);
  d.code_backing_ok=d.walk.backing_stop==FMM_VARS_VALID;
  if(d.code_backing_ok)d.byte_ok=instruction_byte(m,gpa,&d.original);
 }
 *out=d;return true;
}

static_assert(UINT64_C(0x100000000) + FWM_HIGH_BYTES <= PCI_MMIO64_BASE, "PCI aperture overlaps RAM");

fmm_paging_policy fmm_profile_policy(bool startup_cache_state) {
    const auto *profile = syle_mach_active_profile();
    const bool extended = profile->win_guest_policy;
    const bool boot_linux = profile->boot_linux;
    const bool de_cfg = profile->mmio_de_config;
    const uint32_t phys_bits = profile->high_ram ? 36u : 32u;
    const uint64_t phys_page_mask = ((UINT64_C(1) << phys_bits) - 1) & ~UINT64_C(4095);
    const uint64_t cr4_extra = extended ? (FCM_FSGSBASE | FCM_OSXSAVE) : UINT64_C(0);
    const uint64_t cr4_pce = extended ? (UINT64_C(1) << 8) : UINT64_C(0);

    uint64_t cr4_allowed = UINT64_C(0x2660);
    if (boot_linux)
        cr4_allowed = UINT64_C(0x26f8) | cr4_pce | cr4_extra;
    else if (de_cfg)
        cr4_allowed = UINT64_C(0x2668);

    const uint64_t page_mask = extended ? phys_page_mask : UINT64_C(0xfffff000);
    /* Address bits above the guest MAXPHYADDR through bit 51 are reserved.
     * Bits 62:52 are ignored with protection keys disabled. */
    const uint64_t reserved =
        extended ? (UINT64_C(0x000ffffffffff000) & ~phys_page_mask) : UINT64_C(0x7fffffff00000000);

    x86_paging_mode_policy policy{};
    policy.cr4_allowed = cr4_allowed;
    policy.page_mask = page_mask;
    policy.cr0_optional = (extended || startup_cache_state) ? UINT64_C(0x60000000) : UINT64_C(0);
    policy.efer_optional = extended ? 0x801u : (boot_linux ? 1u : 0u);
    policy.code =
        boot_linux ? (extended ? X86_PAGING_FLAT64_USER32 : X86_PAGING_FLAT64) : X86_PAGING_KERNEL64;
    return fmm_paging_policy{policy, reserved};
}

extern "C" bool fmm_profile_allow_mmio64(void) { return syle_mach_active_profile()->win_guest_policy; }
