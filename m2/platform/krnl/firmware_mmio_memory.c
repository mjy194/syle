#include "firmware_mmio_memory.h"
#include "firmware_cpu_mode.h"
#ifdef SYLE_M2_WINDOWS
#include "firmware_windows_cs.h"
#endif
static bool canonical(uint64_t x){return (x>>47)==0||(x>>47)==0x1ffff;}
/* Only separately admitted IRQ DE profile; default binary mask unchanged. */
#ifdef SYLE_FIRMWARE_BOOT_LINUX
#define FMM_CR4_ALLOWED (UINT64_C(0x26f8)|FCM_PCE|FCM_EXTRA)
#elif defined(SYLE_FMM_DE_CONFIG)
#define FMM_CR4_ALLOWED UINT64_C(0x2668)
#else
#define FMM_CR4_ALLOWED UINT64_C(0x2660)
#endif
#ifdef SYLE_M2_WINDOWS
#define FMM_PAGE_MASK WIN_PHYS_PAGE_MASK
#else
#define FMM_PAGE_MASK UINT64_C(0xfffff000)
#endif
static bool mode(const struct fmm_memory*m){return m&&m->memory&&m->memory->prepared&&!m->memory->quarantined&&m->memory->owner.map&&
 (m->cr0&0x80000031)==0x80000031&&!(m->cr0&~(UINT64_C(0x8005003b)|
#ifdef SYLE_M2_WINDOWS
 UINT64_C(0x60000000)
#else
 (m->ap_startup_cache_state?UINT64_C(0x60000000):0)
#endif
))&&
 (m->cr4&32)&&!(m->cr4&~FMM_CR4_ALLOWED)&&

#ifdef SYLE_M2_WINDOWS
 (m->efer&~UINT64_C(0x801))==0x500&&
#elif defined(SYLE_FIRMWARE_BOOT_LINUX)
 (m->efer&~UINT64_C(1))==0x500&&
#else
 m->efer==0x500&&
#endif
 !(m->cr3&~(FMM_PAGE_MASK|0x18))&&!m->cs_base&&m->cs_selector&&
#ifdef SYLE_FIRMWARE_BOOT_LINUX
 (((m->cs_selector&7)==0&&(m->cs_ar&~0x8001u)==0x209a)||((m->cs_selector&7)==3&&
#ifdef SYLE_M2_WINDOWS
 ((m->cs_ar&~0x8001u)==0x20fa||win_compat_cs(m->cs_selector,m->cs_ar))
#else
 (m->cs_ar&~1u)==0xa0fa
#endif
 ));
#else
 !(m->cs_selector&7)&&(m->cs_ar&~1u)==0xa09a;
#endif
}
static bool read64(const struct fmm_memory*m,uint64_t p,uint64_t*out){
#ifdef SYLE_M2_WINDOWS
 if(m->nested_ram&&!m->nested_ram(p,1,&p))return false;
#endif
 if(!fwm_ram_range(p,8))return false;
 if(!fwm_owned_page(m->memory,m->memory->ram[fwm_ram_index(p)]))return false;
 uint8_t b[8];if(!fwm_read_ram(m->memory,p,b,8))return false;
 uint64_t v=0;for(unsigned i=0;i<8;i++)v|=(uint64_t)b[i]<<(i*8);*out=v;return true;
}
#ifdef SYLE_M2_WINDOWS
/* Address bits above the guest MAXPHYADDR through bit 51 are reserved.
 * Bits 62:52 are ignored with protection keys disabled. */
#define FMM_RESERVED_ADDRESS_BITS (UINT64_C(0x000ffffffffff000)&~WIN_PHYS_PAGE_MASK)
#else
#define FMM_RESERVED_ADDRESS_BITS UINT64_C(0x7fffffff00000000)
#endif
struct leaf_update {uint64_t slot,before,after;};
static bool walk(const struct fmm_memory*m,uint64_t va,enum fmm_access access,
 uint64_t*out,uint64_t *attributes,struct leaf_update *update){
 if(!out||!mode(m)||!canonical(va)||access>FMM_EXEC||(int)access<0)return false;
#ifdef SYLE_M2_WINDOWS
 if(win_compat_cs(m->cs_selector,m->cs_ar)&&va>UINT32_MAX)return false;
#endif
 uint64_t table=m->cr3&FMM_PAGE_MASK;bool rw=true,user=true;
#ifdef SYLE_M2_WINDOWS
 bool nx=false;
#endif
 for(unsigned level=0;level<4;level++){
#ifdef SYLE_M2_WINDOWS
  if(!m->nested_ram)
#endif
   if(!fwm_ram_range(table,4096))return false;
  unsigned shift=39-9*level;uint64_t e;
  uint64_t slot=table+((va>>shift)&511)*8;
  bool track_leaf=update&&level==3;
  if(!read64(m,slot,&e)||!(e&1)||(!(e&32)&&!track_leaf)||
     (e&FMM_RESERVED_ADDRESS_BITS))return false;
  if((e>>63)&&(!(m->efer&0x800)||access==FMM_EXEC))return false;
#ifdef SYLE_M2_WINDOWS
  nx=nx||!!(e>>63);
#endif
  rw=rw&&!!(e&2);user=user&&!!(e&4);
#ifdef SYLE_FIRMWARE_BOOT_LINUX
  if((m->cs_selector&3)==3&&!user)return false;
#endif
  if(access==FMM_WRITE&&!rw&&(m->cr0&(1u<<16)))return false;
  bool huge=(e&128)&&level==2;
  if((e&128)&&level<2)return false;
  if(level==3||huge){
   if(access==FMM_WRITE&&!(e&64)&&!track_leaf)return false;
   if(track_leaf)*update=(struct leaf_update){slot,e,e|32|(access==FMM_WRITE?64:0)};
   uint64_t mask=huge?UINT64_C(0x1fffff):4095;
   if(huge&&(e&UINT64_C(0x1fe000)))return false;
   *out=(e&FMM_PAGE_MASK&~mask)|(va&mask);if(attributes){
    *attributes=(rw?0x400:0)|(user?0x200:0);
#ifdef SYLE_M2_WINDOWS
    if(nx)*attributes|=0x800;
#endif
   }
   return true;
  }
  table=e&FMM_PAGE_MASK;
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
 const uint8_t*v=f->owner.map(f->owner.context,f->flash[i]);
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
#ifdef SYLE_M2_WINDOWS
  if(m->nested_ram&&(!m->nested_ram(p,4,&p)||!fwm_ram_range(p,count)))break;
#endif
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
 uint32_t reason,uint64_t q,uint64_t gla,uint64_t gpa,uint32_t vector,uint64_t base,uint64_t size,struct leaf_update *update){
#ifdef SYLE_M2_WINDOWS
 const uint64_t access_bits=0xe00, allowed_bits=0xc00;
#else
 const uint64_t access_bits=0x600, allowed_bits=0x400;
#endif
 if(!mode(m)||base<FWM_RAM_SIZE||base>=UINT64_C(0x100000000)||size>UINT64_C(0x100000000)-base||
    base>=m->memory->layout.vars.base||size>m->memory->layout.vars.base-base||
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
#ifdef SYLE_M2_WINDOWS
bool fmm_nested_device_access(const struct fmm_memory *m,uint64_t va,unsigned width,bool write,
 uint64_t q,uint64_t gla,uint64_t gpa){
 uint64_t pa,attrs=0,l1_slot;
 struct leaf_update leaf={0};
 if(!m->nested_ram||(width!=4&&width!=8)||(gpa&(width-1))||(va&4095)+width>4096||va!=gla||
    (q&~UINT64_C(0xc00))!=(write?0x182u:0x181u)||
    !walk(m,va,write?FMM_WRITE:FMM_READ,&pa,&attrs,&leaf)||pa!=gpa)return false;
 if((q&0xe00)!=(m->advanced_ept_info?attrs:0))return false;
 if(leaf.before==leaf.after)return true;
 return m->nested_ram(leaf.slot,2,&l1_slot)&&fwm_ram_range(l1_slot,8)&&
        fwm_owned_page(m->memory,m->memory->ram[fwm_ram_index(l1_slot)])&&
        fwm_write_ram(m->memory,l1_slot,&leaf.after,sizeof leaf.after);
}
/* A device EPT exit may precede the CPU's A/D update. The request fits
 * one page and the guest's sole vCPU is stopped throughout validation. */
bool fmm_device_access(const struct fmm_memory*m,uint64_t va,unsigned width,bool write,
 uint32_t reason,uint64_t q,uint64_t gla,uint64_t gpa,uint32_t vector,uint64_t base){
 struct leaf_update leaf={0};
 if(!validate_device(m,va,width,write,reason,q,gla,gpa,vector,base,4096,&leaf))return false;
 return leaf.before==leaf.after||fwm_write_ram(m->memory,leaf.slot,&leaf.after,sizeof leaf.after);
}
#endif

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
 unsigned slots[]={0,1,3,FWM_FLASH_TABLE_START+(unsigned)((gpa-UINT64_C(0xffc00000))>>21)};
 unsigned shifts[]={39,30,21,12};
 for(unsigned level=0;level<4;level++){
  uint64_t pa=f->tables[slots[level]];if(!fwm_owned_page(f,pa))return false;
  for(unsigned earlier=0;earlier<level;earlier++)if(pa==f->tables[slots[earlier]])return false;
  const uint8_t*p=f->owner.map(f->owner.context,pa);if(!p||((uintptr_t)p&4095))return false;
  unsigned off=(unsigned)((gpa>>shifts[level])&511)*8;uint64_t entry=0;
  for(unsigned i=0;i<8;i++)entry|=(uint64_t)p[off+i]<<(i*8);
  uint64_t expected=level==3?(token|1|fwm_leaf_type(f,gpa)):(f->tables[slots[level+1]]|7);
  if(entry!=expected)return false;
 }
 *out=token;return true;
}
bool fmm_read_vars_byte(const struct firmware_memory*f,uint64_t gpa,uint8_t*out){
 uint64_t token;if(!out||!vars_token(f,gpa,&token))return false;
 const uint8_t*p=f->owner.map(f->owner.context,token);if(!p||((uintptr_t)p&4095))return false;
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
 unsigned slots[]={0,1,3,FWM_FLASH_TABLE_START+(unsigned)((gpa-UINT64_C(0xffc00000))>>21)};
 unsigned shifts[]={39,30,21,12};
 for(unsigned level=0;level<4;level++){
  uint64_t pa=f->tables[slots[level]];if(!fwm_owned_page(f,pa))return false;
  for(unsigned earlier=0;earlier<level;earlier++)if(pa==f->tables[slots[earlier]])return false;
  const uint8_t*p=f->owner.map(f->owner.context,pa);if(!p||((uintptr_t)p&4095))return false;
  unsigned off=(unsigned)((gpa>>shifts[level])&511)*8;uint64_t entry=0;
  for(unsigned i=0;i<8;i++)entry|=(uint64_t)p[off+i]<<(i*8);
  uint64_t expected=level==3?(token|5|fwm_leaf_type(f,gpa)):(f->tables[slots[level+1]]|7);
  if(entry!=expected)return false;
 }
 *out=token;return true;
}
bool fmm_read_code_byte(const struct firmware_memory*f,uint64_t gpa,uint8_t*out){
 uint64_t token;if(!out||!code_token(f,gpa,&token))return false;
 const uint8_t*p=f->owner.map(f->owner.context,token);if(!p||((uintptr_t)p&4095))return false;
 *out=p[gpa&4095];return true;
}
bool fmm_code_probe_candidate(const struct firmware_memory*f,uint64_t*address,uint8_t*original){
 if(!f||!address||!original)return false;
 /* Scan the first erase block; validate/map once per page, not per byte. */
 for(unsigned offset=0;offset<65536;offset+=4096){
  uint64_t gpa=UINT64_C(0xffc84000)+offset,token;
  if(!code_token(f,gpa,&token))return false;
  const uint8_t*p=f->owner.map(f->owner.context,token);if(!p||((uintptr_t)p&4095))return false;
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
 unsigned slots[]={0,1,3,FWM_FLASH_TABLE_START+(unsigned)((gpa-UINT64_C(0xffc00000))>>21)};
 unsigned shifts[]={39,30,21,12};
 for(unsigned level=0;level<4;level++){
  uint64_t pa=f->tables[slots[level]];d->backing_stop=FMM_VARS_OWNER;if(!fwm_owned_page(f,pa))return;
  d->backing_stop=FMM_VARS_ALIAS;
  for(unsigned earlier=0;earlier<level;earlier++)if(pa==f->tables[slots[earlier]])return;
  d->backing_stop=FMM_VARS_EPT_READ;const uint8_t*p=f->owner.map(f->owner.context,pa);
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
 struct fmm_vars_diagnostic d={0};
 d.mode_ok=mode(m);d.canonical=canonical(va);
 if(!d.mode_ok||!d.canonical){*out=d;return true;}
 d.read_ok=translate(m,va,FMM_READ,&d.read_gpa,&d.read_attributes);
 d.write_ok=translate(m,va,FMM_WRITE,&d.write_gpa,&d.write_attributes);
 uint64_t token;d.vars_backing_ok=vars_token(m->memory,expected_gpa,&token);
 diagnose_backing(m->memory,expected_gpa,&d);
 uint64_t table=m->cr3&FMM_PAGE_MASK;
 for(unsigned level=0;level<4;level++){
  if(!fwm_ram_range(table,4096)){d.stop=FMM_DIAG_TABLE_RANGE;break;}
  if(!fwm_owned_page(m->memory,m->memory->ram[table/4096])){d.stop=FMM_DIAG_TABLE_OWNER;break;}
  uint64_t address=table+((va>>(39-9*level))&511)*8,e;
  if(!read64(m,address,&e)){d.stop=FMM_DIAG_TABLE_READ;break;}
  d.entries[d.count++]=(struct fmm_walk_entry){table,address,e};
  if(!(e&1)||!(e&32)||(e&UINT64_C(0xffffffff00000000))||((e&128)&&level<2)){
   d.stop=FMM_DIAG_ENTRY_SHAPE;break;
  }
  if(level==3||((e&128)&&level==2)){
   d.stop=((level==2)&&(e&UINT64_C(0x1fe000)))?FMM_DIAG_ENTRY_SHAPE:FMM_DIAG_LEAF;break;
  }
  table=e&FMM_PAGE_MASK;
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
 unsigned slots[]={0,1,3,FWM_FLASH_TABLE_START+(unsigned)((gpa-UINT64_C(0xffc00000))>>21)};
 unsigned shifts[]={39,30,21,12};
 for(unsigned level=0;level<4;level++){
  uint64_t pa=f->tables[slots[level]];d->backing_stop=FMM_VARS_OWNER;if(!fwm_owned_page(f,pa))return;
  d->backing_stop=FMM_VARS_ALIAS;
  for(unsigned earlier=0;earlier<level;earlier++)if(pa==f->tables[slots[earlier]])return;
  d->backing_stop=FMM_VARS_EPT_READ;const uint8_t*p=f->owner.map(f->owner.context,pa);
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
 struct fmm_code_diagnostic d={0};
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
