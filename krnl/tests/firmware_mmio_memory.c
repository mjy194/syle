#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200112L
#ifdef SYLE_WINDOWS_GUEST
#include "../../hv/firmware_mmio_memory.h"
#include "../../hv/arch/x86/code_segment.h"
#else
#include "../../hv/firmware_mmio_memory.h"
#endif
#include "../../hv/guest_mmio_mov.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#define COUNT (FWM_RAM_PAGES+FWM_FLASH_PAGES+FWM_TABLE_PAGES)
#define BASE UINT64_C(0x100000000)
struct heap {unsigned char*bytes;bool used[COUNT];unsigned allocs,live,maps,wbs,releases,reclaimed_ram;
 unsigned fail_alloc,fail_map,fail_wb,fail_free,duplicate_at,bad_at,unaligned_map;
 uint64_t bad_value;};
static unsigned idx(uint64_t p){assert(p>=BASE&&p<BASE+(uint64_t)COUNT*4096&&!(p&4095));return (unsigned)((p-BASE)/4096);}
static void reclaim_zeroed_ram(struct heap*h,unsigned upto){
 if(upto>FWM_RAM_PAGES)upto=FWM_RAM_PAGES;
 if(upto>h->reclaimed_ram){
  (void)madvise(h->bytes+(size_t)h->reclaimed_ram*4096,(size_t)(upto-h->reclaimed_ram)*4096,MADV_DONTNEED);
  h->reclaimed_ram=upto;
 }
}
static uint64_t alloc(void*x){struct heap*h=x;unsigned n=++h->allocs;
 if(n==h->fail_alloc)return 0;
 if(n==h->duplicate_at)return BASE;
 if(n==h->bad_at)return h->bad_value;
 if(n>4096&&n<=FWM_RAM_PAGES&&((n-1)&4095u)==0)reclaim_zeroed_ram(h,n-1);
 else if(n==FWM_RAM_PAGES+1)reclaim_zeroed_ram(h,FWM_RAM_PAGES);
 assert(n<=COUNT&&!h->used[n-1]);h->used[n-1]=true;h->live++;return BASE+(uint64_t)(n-1)*4096;
}
static bool release(void*x,uint64_t p){struct heap*h=x;unsigned i=idx(p);assert(h->used[i]);h->releases++;if(i+1==h->fail_free)return false;h->used[i]=false;h->live--;return true;}
static void*map(void*x,uint64_t p){struct heap*h=x;unsigned i=idx(p);assert(h->used[i]);h->maps++;
 if(h->maps==h->fail_map)return 0;
 return h->bytes+(uint64_t)i*4096+(h->maps==h->unaligned_map?1:0);
}
static bool wb(void*x,uint64_t p){struct heap*h=x;assert(h->used[idx(p)]);return ++h->wbs!=h->fail_wb;}

static void put(struct firmware_memory*m,uint64_t a,uint64_t v){assert(fwm_write_ram(m,a,&v,8));}
/* L2 page tables use a different GPA range than their backing in L1. */
static bool nested_write_allowed;
static uint64_t nested_write_denied;
static bool nested_test_ram(uint64_t addr,unsigned access,uint64_t *l1){
 if((access==1||(access==2&&nested_write_allowed&&addr!=nested_write_denied))&&addr>=0x10000&&addr<0x16000){
  *l1=addr-0xf000;
  return true;
 }
 if(access==4&&addr<4096){*l1=0x8000+addr;return true;}
 return false;
}
static void check_nested_access(struct firmware_memory *mem,struct fmm_memory f){
 f.nested_ram=nested_test_ram;
 f.advanced_ept_info=true;
 f.cr3=0x10000;
 put(mem,0x1000,0x11023);
 put(mem,0x2000,0x12023);
 put(mem,0x3000,0xe3);
 put(mem,0x2018,0x13023);
 put(mem,0x4000+503*8,0x14023);
 put(mem,0x5000,0xfee00063);
 put(mem,0x8000,0x12345678);
 uint8_t bytes[15];
 assert(fmm_fetch(&f,0,bytes)==15&&bytes[0]==0x78);
 assert(!fmm_fetch(&f,4096,bytes));
 uint64_t va=0xfee00300;
 assert(fmm_nested_device_access(&f,va,4,false,0x581,va,va));
 assert(fmm_nested_device_access(&f,va,4,true,0x582,va,va));
 assert(fmm_nested_device_access(&f,va,8,false,0x581,va,va));
 assert(!fmm_nested_device_access(&f,va+4,8,false,0x581,va+4,va+4));
 assert(!fmm_nested_device_access(&f,va,2,false,0x581,va,va));
 assert(!fmm_nested_device_access(&f,va,4,true,0x581,va,va));
 assert(!fmm_nested_device_access(&f,va,4,false,0x581,va,va+4));
 assert(!fmm_nested_device_access(&f,va,4,false,0x581,va+4,va));
 /* Nested translation must authorize every ancestor write before any change. */
 put(mem,0x1000,0x11003);put(mem,0x2018,0x13003);
 put(mem,0x4000+503*8,0x14003);put(mem,0x5000,0xfee00003);
 assert(!fmm_device_access(&f,va,4,true,48,0x582,va,va,0,0xfee00000));
 assert(!fmm_nested_device_access(NULL,va,4,true,0x582,va,va));
 nested_write_allowed=true;nested_write_denied=0x14000;
 assert(!fmm_nested_device_access(&f,va,4,true,0x582,va,va));
 uint64_t entry;
 assert(fwm_read_ram(mem,0x1000,&entry,8)&&entry==0x11003);
 assert(fwm_read_ram(mem,0x2018,&entry,8)&&entry==0x13003);
 nested_write_denied=0;
 assert(fmm_nested_device_access(&f,va,4,true,0x582,va,va));
 assert(fwm_read_ram(mem,0x1000,&entry,8)&&entry==0x11023);
 assert(fwm_read_ram(mem,0x2018,&entry,8)&&entry==0x13023);
 assert(fwm_read_ram(mem,0x4000+503*8,&entry,8)&&entry==0x14023);
 assert(fwm_read_ram(mem,0x5000,&entry,8)&&entry==0xfee00063);
 nested_write_allowed=false;
 put(mem,0x1000,0x16023);
 assert(!fmm_fetch(&f,0,bytes));
}
static void check_paging_policy(struct firmware_memory*m,struct fmm_memory f){
 struct fmm_paging_policy policy={
  .mode={.cr4_allowed=0x2660,.page_mask=UINT64_C(0xffffff000),
         .efer_optional=0x800,.code=X86_PAGING_KERNEL64},
  .reserved_entry_bits=UINT64_C(0x000ffff000000000)};
 f.paging_policy=&policy;f.efer=0xd00;
 struct fmm_paging_policy startup=policy;
 startup.mode.efer_optional=0;
 m->paging_policy=&policy;m->startup_paging_policy=&startup;
 put(m,0x1000,UINT64_C(0x8000000000002023));
 put(m,0x2000,0x3023);put(m,0x3000,UINT64_C(0x1000000e3));
 uint64_t pa=0;
 assert(fmm_translate(&f,0x123,FMM_READ,&pa)&&pa==UINT64_C(0x100000123));
 f.paging_policy=0;
 assert(fmm_translate(&f,0x123,FMM_READ,&pa)&&pa==UINT64_C(0x100000123));
 f.ap_startup_cache_state=true;
 assert(!fmm_translate(&f,0x123,FMM_READ,&pa));
 f.paging_policy=&policy;
 assert(fmm_translate(&f,0x123,FMM_READ,&pa));
 f.paging_policy=0;f.ap_startup_cache_state=false;
 struct fmm_vars_diagnostic diagnostic;
 assert(fmm_diagnose_vars_write(&f,0x123,0,&diagnostic));
 assert(diagnostic.mode_ok&&diagnostic.read_ok&&diagnostic.count==3&&
        diagnostic.stop==FMM_DIAG_LEAF&&diagnostic.read_gpa==UINT64_C(0x100000123));
 pa=0xdead;assert(!fmm_translate(&f,0x123,FMM_EXEC,&pa)&&pa==0xdead);
 /* One immutable policy per operation; narrowing it rejects the same leaf. */
 policy.mode.page_mask=UINT64_C(0xfffff000);
 policy.reserved_entry_bits=UINT64_C(0x000fffff00000000);
 assert(!fmm_translate(&f,0x123,FMM_READ,&pa)&&pa==0xdead);
 policy.mode.page_mask=UINT64_C(0xffffff000);
 policy.reserved_entry_bits=UINT64_C(0x000ffff000000000);
 policy.mode.efer_optional=0;
 assert(!fmm_translate(&f,0x123,FMM_READ,&pa)&&pa==0xdead);
 m->paging_policy=0;m->startup_paging_policy=0;
 puts("explicit paging policy: high physical leaf, NX read/fetch distinction and capability narrowing PASS");
}
int main(void){
 struct heap*h=calloc(1,sizeof*h);struct firmware_memory*m=calloc(1,sizeof*m);assert(h&&m);
 h->bytes=mmap(NULL,(size_t)COUNT*4096,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
 assert(h->bytes!=MAP_FAILED);
 unsigned char code[65536],vars[4096];memset(code,0x90,sizeof code);memset(vars,0xcc,sizeof vars);
 struct sg_memory_ops o={h,alloc,release,map,wb};
 assert(fwm_prepare(m,&o,code,sizeof code,vars,sizeof vars,36));
 struct fmm_memory f={.memory=m,.cr0=0x80000033,.cr3=0x1000,.cr4=0x2660,.efer=0x500,.cs_base=0,.cs_ar=0xa09b,.cs_selector=8,.advanced_ept_info=false};
 check_paging_policy(m,f);
 check_nested_access(m,f);
 puts("Nested MMIO non-identity page tables, execute permission and exit evidence PASS");
#ifdef SYLE_WINDOWS_GUEST
 f.advanced_ept_info=true;
#endif
 /* Identity low RAM, upper ROM and APIC through distinct owned low-RAM PTs. */
 put(m,0x1000,0x2023);put(m,0x2000,0x3023);put(m,0x2018,0x4023);
 put(m,0x3000,0xe3); /* 2MiB RAM RWAD */
 put(m,0x4000+511*8,0x5023);
 for(unsigned i=0;i<16;i++)put(m,0x5000+(496+i)*8,0xffff0000ULL+(uint64_t)i*4096+0x63);
 put(m,0x4000+503*8,0x6023);put(m,0x6000,0xfee00063);
 uint64_t p=0xdead;uint8_t b[15];
#ifdef SYLE_WINDOWS_GUEST
 f.advanced_ept_info=true;
 struct fmm_memory user=f;user.cs_selector=0x33;user.cs_ar=0x20fb;
 put(m,0x1000,0x2027);put(m,0x2000,0x3027);put(m,0x3000,0xe7);
 assert(fmm_translate(&user,0,FMM_EXEC,&p)&&p==0);
 user.cs_ar=0xa0fb;assert(fmm_translate(&user,0,FMM_EXEC,&p)&&p==0);
 user.cs_selector=0x23;user.cs_ar=0xc0fb;
 assert(fmm_translate(&user,0,FMM_EXEC,&p)&&p==0);
 /* Make the 4 GiB alias present so rejection exercises the segment limit. */
 put(m,0x2020,0x3027);
 assert(!fmm_translate(&user,UINT64_C(1)<<32,FMM_EXEC,&p));
 assert(x86_flat_user_next_ip(0x23,0xc0fb,UINT64_C(1)<<32)==0);
 assert(x86_flat_user_next_ip(0x33,0xa0fb,UINT64_C(1)<<32)==(UINT64_C(1)<<32));
 user.cs_ar=0xe0fb;assert(!fmm_translate(&user,0,FMM_EXEC,&p)); /* L and D */
 user.cs_ar=0xc0fb;
 const uint64_t compat_ip=0x7669934c;
 put(m,0x2008,0x3027);put(m,0x3000+8*((compat_ip>>21)&511),0xe7);
 const uint8_t cpuid[2]={0x0f,0xa2};
 assert(fwm_write_ram(m,compat_ip&0x1fffff,cpuid,sizeof cpuid));
 assert(fmm_fetch(&user,compat_ip,b)>=2 && !memcmp(b,cpuid,2));
 put(m,0x2000,0x3023);assert(!fmm_translate(&user,0,FMM_EXEC,&p));
 put(m,0x3000,0xe3);
 put(m,0x1000,0x2023|(UINT64_C(1)<<52));
 assert(fmm_translate(&f,0,FMM_EXEC,&p)&&p==0);
 put(m,0x1000,0x2023|(UINT64_C(1)<<32));
 assert(!fmm_translate(&f,0,FMM_EXEC,&p));
 put(m,0x1000,0x2023);
 /* REP MOVS RAM operand: preflight writes, complete A/D, never accept MMIO as RAM. */
 uint8_t *operand=0;
 put(m,0x2018,0x4003);put(m,0x4000+503*8,0x6003);put(m,0x6000,0x9003);
 assert(fmm_prepare_ram_operand(&f,0xfee00000,4,true,&operand));
 operand[0]=0xab;uint64_t observed=0;
 assert(fwm_read_ram(m,0x9000,&observed,1)&&observed==0xab);
 put(m,0x6000,0x9001);f.cr0|=0x10000;
 assert(!fmm_prepare_ram_operand(&f,0xfee00000,4,true,&operand));
 assert(!fmm_prepare_ram_operand(&f,0xfee00fff,4,false,&operand));
 put(m,0x6000,0xfee00063);
 assert(!fmm_prepare_ram_operand(&f,0xfee00000,4,false,&operand));
 f.efer|=UINT64_C(1)<<11;
 const uint64_t nx=UINT64_C(1)<<63, mmio=0xfee00000;
 put(m,0x2018,0x4023|nx);
 assert(fmm_translate(&f,mmio,FMM_READ,&p)&&p==mmio);
 assert(!fmm_translate(&f,mmio,FMM_EXEC,&p));
 assert(fmm_validate(&f,mmio,4,false,48,0xd81,mmio,mmio,0,mmio,4096));
 assert(!fmm_validate(&f,mmio,4,false,48,0x581,mmio,mmio,0,mmio,4096));
 put(m,0x2018,0x4023);put(m,0x6000,0xfee00063|nx);
 assert(fmm_validate(&f,mmio,4,true,48,0xd82,mmio,mmio,0,mmio,4096));
 put(m,0x6000,(mmio|nx|0x1b));
 uint64_t leaf;
 assert(!fmm_device_access(&f,mmio,4,false,48,0x581,mmio,mmio,0,mmio));
 assert(fwm_read_ram(m,0x6000,&leaf,8)&&leaf==(mmio|nx|0x1b));
 assert(fmm_device_access(&f,mmio,4,false,48,0xd81,mmio,mmio,0,mmio));
 assert(fwm_read_ram(m,0x6000,&leaf,8)&&leaf==(mmio|nx|0x3b));
 assert(fmm_device_access(&f,mmio,4,true,48,0xd82,mmio,mmio,0,mmio));
 assert(fwm_read_ram(m,0x6000,&leaf,8)&&leaf==(mmio|nx|0x7b));
 f.efer&=~(UINT64_C(1)<<11);
 assert(!fmm_validate(&f,mmio,4,false,48,0xd81,mmio,mmio,0,mmio,4096));
#ifdef SYLE_WINDOWS_RAM_4G
 /* Diagnostic walkers must index split low/high RAM through the layout. */
 uint8_t root_page[4096];
 const uint64_t saved_cr3=f.cr3,high_root=UINT64_C(0x100001000);
 assert(fwm_read_ram(m,saved_cr3,root_page,sizeof root_page));
 assert(fwm_write_ram(m,high_root,root_page,sizeof root_page));
 f.cr3=high_root;
 struct fmm_vars_diagnostic high_diag;
 assert(fmm_diagnose_vars_write(&f,0,m->layout.vars.base,&high_diag));
 assert(high_diag.mode_ok&&high_diag.count&&high_diag.entries[0].table_gpa==high_root);
 f.cr3=saved_cr3;
 /* Regression: the failed bare-metal EPT read at 0x800118000, q=0x581. */
 const uint64_t high=UINT64_C(0x800118000);
 put(m,0x2100,0x7023);put(m,0x7000,0x8023);put(m,0x88c0,high|3);
 assert(fmm_device_access(&f,high,4,false,48,0x581,high,high,0,high));
 assert(fwm_read_ram(m,0x88c0,&leaf,8)&&leaf==(high|0x23));
 assert(fmm_device_access(&f,high,4,true,48,0x582,high,high,0,high));
 assert(fwm_read_ram(m,0x88c0,&leaf,8)&&leaf==(high|0x63));
 /* OVMF also maps PCI space with 2 MiB leaves. EPT can precede A/D. */
 put(m,0x1000,0x2003);put(m,0x2100,0x7003);
 put(m,0x7000,UINT64_C(0x800000000)|0x83);
 /* Full validation precedes all A/D changes, including ancestors. */
 assert(!fmm_device_access(&f,high,4,false,48,0x581,high,high+4,0,high));
 assert(fwm_read_ram(m,0x1000,&leaf,8)&&leaf==0x2003);
 assert(fwm_read_ram(m,0x2100,&leaf,8)&&leaf==0x7003);
 assert(fmm_device_access(&f,high,4,false,48,0x581,high,high,0,high));
 assert(fwm_read_ram(m,0x7000,&leaf,8)&&leaf==(UINT64_C(0x800000000)|0xa3));
 assert(fwm_read_ram(m,0x1000,&leaf,8)&&leaf==0x2023);
 assert(fwm_read_ram(m,0x2100,&leaf,8)&&leaf==0x7023);
 assert(fmm_device_access(&f,high,4,true,48,0x582,high,high,0,high));
 assert(fwm_read_ram(m,0x7000,&leaf,8)&&leaf==(UINT64_C(0x800000000)|0xe3));
 put(m,0x1000,0x2003);put(m,0x2100,0x7003);put(m,0x7000,0x8003);put(m,0x88c0,high|3);
 f.cr0|=0x10000;
 put(m,0x2100,0x7001);
 assert(!fmm_device_access(&f,high,4,true,48,0x582,high,high,0,high));
 assert(fwm_read_ram(m,0x1000,&leaf,8)&&leaf==0x2003);
 put(m,0x2100,0x7003);
 assert(fmm_device_access(&f,high,4,true,48,0x582,high,high,0,high));
 assert(fwm_read_ram(m,0x1000,&leaf,8)&&leaf==0x2023);
 assert(fwm_read_ram(m,0x2100,&leaf,8)&&leaf==0x7023);
 assert(fwm_read_ram(m,0x7000,&leaf,8)&&leaf==0x8023);
 assert(fwm_read_ram(m,0x88c0,&leaf,8)&&leaf==(high|0x63));
 assert(!fmm_device_access(&f,high,4,false,48,0x581,high,high+4,0,high));
 assert(!fmm_device_access(&f,high,4,false,48,0x181,high,high,0,high));
 put(m,0x88c0,UINT64_C(0x100000000)|0x63);
 assert(!fmm_device_access(&f,high,4,false,48,0x581,high,UINT64_C(0x100000000),0,UINT64_C(0x100000000)));
 put(m,0x88c0,UINT64_C(0x1000000000)|0x63);
 assert(!fmm_device_access(&f,high,4,false,48,0x581,high,UINT64_C(0x1000000000),0,UINT64_C(0x1000000000)));
#endif
 assert(fwm_release(m));assert(!munmap(h->bytes,(size_t)COUNT*4096));free(h);free(m);
 puts("Windows NX and high PCI MMIO EPT evidence PASS");return 0;
#endif
 /* Decode from ROM bytes, not an exit-supplied instruction length. */
 uint8_t*rom=h->bytes+(m->flash[m->flash_pages-1]-BASE);
 rom[0xff0]=0x8b;rom[0xff1]=0x00;
 uint64_t regs[16]={0xfee00020};struct guest_mmio_mov mov;
 assert(guest_mmio_mov_decode(b,fmm_fetch(&f,0xfffffff0,b),0xfffffff0,regs,&mov));
 assert(mov.width==4&&!mov.write&&mov.linear==0xfee00020&&mov.length==2);
 rom[0xff0]=rom[0xff1]=0x90;
 assert(fmm_translate(&f,0xfffffff0,FMM_EXEC,&p)&&p==0xfffffff0);
 assert(fmm_fetch(&f,0xfffffff0,b)==15&&b[0]==0x90);
 assert(fmm_fetch(&f,0xfffffff9,b)==7); /* physical32 top, no wrap */
 assert(fmm_fetch(&f,0xffff0ffa,b)==15); /* ROM cross-page */
 assert(fmm_fetch(&f,0x1ffffa,b)==6); /* stops at absent next PDE */
 /* Device accesses can complete missing A/D updates in every profile.
  * Failed evidence or any mapping failure must leave every entry intact. */
 const uint64_t ad_slots[]={0x1000,0x2018,0x4000+503*8,0x6000};
 const uint64_t ad_values[]={0x2003,0x4003,0x6003,0xfee00003};
 for(unsigned fail=1;fail<=8;fail++){
  for(unsigned i=0;i<4;i++)put(m,ad_slots[i],ad_values[i]);
  h->fail_map=h->maps+fail;
  assert(!fmm_device_access(&f,0xfee00020,8,true,48,0x182,0xfee00020,0xfee00020,0,0xfee00000));
  h->fail_map=0;
  for(unsigned i=0;i<4;i++){
   uint64_t entry;assert(fwm_read_ram(m,ad_slots[i],&entry,8)&&entry==ad_values[i]);
  }
 }
 assert(!fmm_device_access(&f,0xfee00020,8,false,48,0x181,0xfee00020,0xfee00024,0,0xfee00000));
 for(unsigned i=0;i<4;i++){
  uint64_t entry;assert(fwm_read_ram(m,ad_slots[i],&entry,8)&&entry==ad_values[i]);
 }
 assert(!fmm_validate(&f,0xfee00020,8,false,48,0x181,0xfee00020,0xfee00020,0,0xfee00000,4096));
 assert(fmm_device_access(&f,0xfee00020,8,false,48,0x181,0xfee00020,0xfee00020,0,0xfee00000));
 for(unsigned i=0;i<4;i++){
  uint64_t entry;assert(fwm_read_ram(m,ad_slots[i],&entry,8)&&entry==(ad_values[i]|32));
 }
 assert(!fmm_validate(&f,0xfee00020,8,true,48,0x182,0xfee00020,0xfee00020,0,0xfee00000,4096));
 assert(fmm_device_access(&f,0xfee00020,8,true,48,0x182,0xfee00020,0xfee00020,0,0xfee00000));
 for(unsigned i=0;i<4;i++){
  uint64_t entry;assert(fwm_read_ram(m,ad_slots[i],&entry,8)&&entry==(ad_values[i]|32|(i==3?64:0)));
 }
 assert(fmm_validate(&f,0xfee00020,4,false,48,0x181,0xfee00020,0xfee00020,0,0xfee00000,4096));
 assert(fmm_validate(&f,0xfee00020,8,false,48,0x181,0xfee00020,0xfee00020,0,0xfee00000,4096));
 assert(fmm_validate(&f,0xfee00020,4,true,48,0x182,0xfee00020,0xfee00020,0,0xfee00000,4096));
 assert(!fmm_validate(&f,0xfee00020,4,false,48,0x581,0xfee00020,0xfee00020,0,0xfee00000,4096));
 f.advanced_ept_info=true;
 assert(!fmm_validate(&f,0xfee00020,4,false,48,0x181,0xfee00020,0xfee00020,0,0xfee00000,4096));
 assert(fmm_validate(&f,0xfee00020,4,false,48,0x581,0xfee00020,0xfee00020,0,0xfee00000,4096));
 assert(fmm_validate(&f,0xfee00020,4,true,48,0x582,0xfee00020,0xfee00020,0,0xfee00000,4096));
 put(m,0x6000,0xfee00061); /* RO leaf conflicts with reported RW, even WP0. */
 assert(!fmm_validate(&f,0xfee00020,4,false,48,0x581,0xfee00020,0xfee00020,0,0xfee00000,4096));
 assert(!fmm_validate(&f,0xfee00020,4,true,48,0x582,0xfee00020,0xfee00020,0,0xfee00000,4096));
 assert(fmm_validate(&f,0xfee00020,4,false,48,0x181,0xfee00020,0xfee00020,0,0xfee00000,4096));
 put(m,0x1000,0x2027);put(m,0x2018,0x4027);put(m,0x4000+503*8,0x6027);put(m,0x6000,0xfee00067);
 assert(!fmm_validate(&f,0xfee00020,4,false,48,0x581,0xfee00020,0xfee00020,0,0xfee00000,4096));
 put(m,0x1000,0x2023);put(m,0x4000+503*8,0x6023);
 put(m,0x6000,0xfee00063);put(m,0x2018,0x4021); /* Upper-level RW also matters. */
 assert(!fmm_validate(&f,0xfee00020,4,false,48,0x581,0xfee00020,0xfee00020,0,0xfee00000,4096));
 put(m,0x2018,0x4023);
 assert(!fmm_validate(&f,0xfee00020,4,false,48,0x781,0xfee00020,0xfee00020,0,0xfee00000,4096));
 assert(!fmm_validate(&f,0xfee00020,4,false,48,0xd81,0xfee00020,0xfee00020,0,0xfee00000,4096));
 f.advanced_ept_info=false;
 assert(!fmm_fetch(&f,0xfee00000,b));
 /* A translated VARS page is not an instruction source. */
 put(m,0x5000+495*8,m->layout.vars.base|0x63);assert(!fmm_fetch(&f,m->layout.vars.base,b));
 assert(!fmm_validate(&f,0xfee00020,4,false,48,0x181,0xfee00021,0xfee00020,0,0xfee00000,4096));
 assert(!fmm_validate(&f,0xfee00020,4,false,48,0x181,0xfee00020,0xfee00024,0,0xfee00000,4096));
 assert(!fmm_validate(&f,0xfee00fff,4,false,48,0x181,0xfee00fff,0xfee00fff,0,0xfee00000,4096));
 assert(!fmm_validate(&f,0xfee00020,4,false,48,0x181,0xfee00020,0xfee00020,1,0xfee00000,4096));
 assert(!fmm_validate(&f,0xffff0000,4,false,48,0x181,0xffff0000,0xffff0000,0,0xffff0000,4096));
 /* Mapping a high canonical VA works; noncanonical inputs fail unchanged. */
 put(m,0x1000+511*8,0x2023);assert(fmm_translate(&f,0xffffff8000000123ULL,FMM_READ,&p)&&p==0x123);
 p=0xdead;assert(!fmm_translate(&f,0x800000000000ULL,FMM_READ,&p)&&p==0xdead);
 uint64_t bad[]={0x2003,0x2023ULL|(1ULL<<32),0x2023ULL|(1ULL<<63),0x20a3,m->layout.code.base|0x23,0xfee00023};
 for(unsigned i=0;i<sizeof bad/sizeof*bad;i++){put(m,0x1000,bad[i]);assert(!fmm_translate(&f,0,FMM_READ,&p));}put(m,0x1000,0x2023);
 put(m,0x2000,0xe3);assert(!fmm_translate(&f,0,FMM_READ,&p));put(m,0x2000,0x3023); /* 1GiB reject */
 put(m,0x3000,0x20e3);assert(!fmm_translate(&f,0,FMM_READ,&p)); /* reserved 2M */
 put(m,0x3000,0xa3);assert(!fmm_translate(&f,0,FMM_WRITE,&p)); /* D missing */
 put(m,0x3000,0xe1);f.cr0|=0x10000;assert(!fmm_translate(&f,0,FMM_WRITE,&p));f.cr0&=~0x10000ULL;
 assert(fmm_translate(&f,0,FMM_WRITE,&p));put(m,0x3000,0xe3); /* WP0 supervisor semantics */
 /* Ownership failures are rejected before map callbacks; no host PA exposure. */
 uint64_t saved=m->ram[1];unsigned maps=h->maps;m->ram[1]=0xfee00000;assert(!fmm_translate(&f,0,FMM_READ,&p)&&h->maps==maps);m->ram[1]=saved;
 unsigned last=m->flash_pages-1;saved=m->flash[last];m->flash[last]=0xffff0000;assert(!fmm_fetch(&f,0xfffffff0,b));m->flash[last]=saved;
 h->fail_map=h->maps+1;assert(!fmm_fetch(&f,0xfffffff0,b));h->fail_map=0;
 f.cr4|=0x1000;assert(!fmm_fetch(&f,0,b));f.cr4=0x2660;
 f.efer=0xd00;assert(!fmm_fetch(&f,0,b));f.efer=0x500;
 f.cs_ar=0xc09b;assert(!fmm_fetch(&f,0,b));f.cs_ar=0xa09b;
 m->quarantined=true;assert(!fmm_fetch(&f,0,b));m->quarantined=false;
 assert(fwm_release(m)&&!h->live);assert(!fmm_fetch(&f,0,b));assert(!munmap(h->bytes,(size_t)COUNT*4096));free(h);free(m);
 puts("firmware MMIO memory: owned RAM/ROM fetch, strict walks, MMIO evidence PASS");return 0;
}
