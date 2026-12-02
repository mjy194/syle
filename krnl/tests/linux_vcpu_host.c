#include "../../hv/linux_vcpu_host.h"
#include "../../hv/arch/x86/vmx/host_state.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct linux_guest_memory ram;
static struct lvh_context c;
struct mock {unsigned calls,fail,alloc,live,writes;bool used[2],active,cleared,invalidated;unsigned block;uint32_t enc[200];uint64_t val[200];_Alignas(4096) unsigned char page[2][4096];};
static struct mock m;
static bool tick(void){return ++m.calls!=m.fail;}
static bool capture(void*x,struct lvh_host*h){(void)x;if(!tick())return false;*h=(struct lvh_host){.cr0=0x80000033,.cr3=0x2000,.cr4=0x2620,.flags=2,.tr_base=0x8000,.gdt_base=0x9000,.idt_base=0xa000,.dr7=0x400,.tr_access=0x8b,.tr_limit=103,.cs=8,.ss=16,.ds=16,.es=16,.tr=24,.gdt_limit=39,.idt_limit=4095};return true;}
static bool rd(void*x,uint32_t n,uint64_t*v){(void)x;if(!tick())return false;switch(n){case 0x3a:*v=5;break;case 0x480:*v=1ull|(4096ull<<32)|(6ull<<50)|(1ull<<55);break;case 0x48d:case 0x48e:case 0x48f:case 0x490:case 0x48b:*v=0xffffffff00000000ull;break;case 0x48c:*v=(1ull<<6)|(1ull<<14)|(1ull<<20)|(1ull<<25);break;case 0x485:*v=5;break;case 0x486:*v=0x21;break;case 0x487:case 0x489:*v=0xffffffff;break;case 0x488:*v=0x2000;break;case 0x277:*v=0x0007040600070406;break;case 0xc0000080:*v=0x500;break;case 0xc0000100:case 0xc0000101:case 0x174:case 0x175:case 0x176:case 0x1d9:*v=0;break;default:assert(0);}return true;}
static unsigned idx(uint64_t p){assert(p==0x100000||p==0x101000);return (p-0x100000)/4096;}
static uint64_t alloc(void*x){(void)x;if(!tick())return 0;assert(m.alloc<2);unsigned i=m.alloc++;m.used[i]=true;m.live++;return 0x100000+i*4096;}
static uint64_t alloc_vmcs_role(void*x,enum sg_memory_role role){assert(role==SG_MEMORY_VMCS);return alloc(x);}
static bool release(void*x,uint64_t p){(void)x;unsigned i=idx(p);assert(m.used[i]&&(!m.active||(i==1&&m.cleared&&m.invalidated)));if(m.block==4)return false;m.used[i]=false;m.live--;return true;}
static void*map(void*x,uint64_t p){(void)x;if(!tick())return 0;return m.page[idx(p)];}
static bool wb(void*x,uint64_t p){(void)x;assert(m.used[idx(p)]);return tick();}
static bool on(void*x,uint64_t p){(void)x;assert(m.used[idx(p)]&&!m.active);if(!tick())return false;m.active=true;return true;}
static bool clear(void*x,uint64_t p){(void)x;assert(m.active&&m.used[idx(p)]);if(!tick()||m.block==1)return false;m.cleared=true;return true;}
static bool load(void*x,uint64_t p){(void)x;assert(m.active&&m.used[idx(p)]);if(!tick())return false;m.cleared=false;return true;}
static bool write(void*x,uint32_t e,uint64_t v){(void)x;assert(m.active);if(!tick())return false;assert(m.writes<200);m.enc[m.writes]=e;m.val[m.writes++]=v;return true;}
static bool inv(void*x,uint64_t e){(void)x;assert(m.active&&e==ram.eptp);if(!tick()||m.block==2)return false;m.invalidated=true;return true;}
static bool off(void*x){(void)x;assert(m.active);if(!tick()||m.block==3)return false;m.active=false;return true;}
static struct lvh_ops ops={.memory={0,alloc,release,map,wb},.physical_bits=36,.intel_vmx=true,.capture=capture,.read_msr=rd,.vmxon=on,.vmclear=clear,.vmptrld=load,.vmwrite=write,.invept=inv,.vmxoff=off};
static uint64_t value(unsigned e){for(unsigned i=0;i<m.writes;i++)if(m.enc[i]==e)return m.val[i];assert(0);return 0;}
static void reset(void){assert(!m.active&&!m.live);memset(&m,0,sizeof m);memset(&c,0,sizeof c);}
static _Alignas(4096) unsigned char region_bytes[4096];
static unsigned region_calls,region_failure;
static bool region_wb(void *x,uint64_t p){(void)x;(void)p;assert(!region_calls++);return region_failure!=1;}
static void *region_map(void *x,uint64_t p){
 (void)x;(void)p;assert(region_calls++==1);
 return region_failure==2?0:region_bytes+(region_failure==3);
}
static void test_region(void){
 const struct sg_memory_ops memory={.writeback=region_wb,.map=region_map};
 const uint64_t basic=0x12345678;
 uint64_t invalid[]={0,1,4097,UINT64_C(1)<<36,UINT64_MAX};
 for(unsigned i=0;i<sizeof invalid/sizeof *invalid;i++){
  region_calls=0;
  assert(!vmx_region_initialize(invalid[i],basic,36,&memory)&&!region_calls);
 }
 assert(!vmx_region_initialize(4096,basic,64,&memory)&&!region_calls);
 assert(!vmx_region_initialize(UINT64_C(1)<<32,basic|(UINT64_C(1)<<48),36,&memory)&&!region_calls);
 for(region_failure=0;region_failure<=3;region_failure++){
  region_calls=0;memset(region_bytes,0xa5,sizeof region_bytes);
  bool ok=vmx_region_initialize((UINT64_C(1)<<36)-4096,basic,36,&memory);
  assert(ok==(region_failure==0));
  assert(region_calls==(region_failure==1?1u:2u));
  if(ok){
   assert(region_bytes[0]==0x78&&region_bytes[1]==0x56&&region_bytes[2]==0x34&&region_bytes[3]==0x12);
   for(unsigned i=4;i<sizeof region_bytes;i++)assert(region_bytes[i]==0);
  }else for(unsigned i=0;i<sizeof region_bytes;i++)assert(region_bytes[i]==0xa5);
 }
 region_failure=region_calls=0;
 assert(vmx_region_initialize(UINT64_C(0xfffff000),basic|(UINT64_C(1)<<48),52,&memory));
}
int main(void){
 test_region();
 ram.prepared=true;ram.plan.ram_size=LGM_RAM_SIZE;ram.plan.kernel_addr=0x1000000;ram.plan.kernel_size=0x100000;ram.plan.kernel_envelope=0xa00000;ram.plan.entry_addr=0x1000200;ram.plan.params_addr=0x90000;
 ram.entry=(struct lb_entry_state){0x1000200,0x90000,0x80000,0x80000033,0x1000,0x620,0x500,0x4000,47,0x10,0x18};
 for(unsigned i=0;i<LGM_PAGE_COUNT;i++)ram.pages[i]=0x10000000ull+4096ull*i;
 for(unsigned i=0;i<LGM_TABLE_COUNT;i++)ram.tables[i]=0x30000000ull+4096ull*i;
 ram.eptp=ram.tables[0]|0x1e;
 assert(lvh_open(&c,&ops,&ram,0x80000,0x400000));unsigned steps=m.calls;
 assert(c.ready&&c.cpu.active&&m.live==2);assert(value(0x6c02)==0x2000&&value(0xc0c)==24&&value(0x6c16)==0x400000&&value(0x2c02)==0x500);
 assert(m.page[0][0]==1&&m.page[1][0]==1);
 /* CPU disable retains VMCS/VMXON storage until explicit close. */
 uint64_t on_page=c.cpu.page,cs_page=c.vmcs.page;
 assert(lvh_detach_vmcs(&c)&&c.cpu.active&&!c.ready&&m.active&&m.live==2);
 assert(c.vmcs.detached&&c.cpu.page==on_page&&c.vmcs.page==cs_page);
 unsigned detached_calls=m.calls;
 assert(lvh_detach_vmcs(&c)&&m.calls==detached_calls);
 assert(lvh_quiesce(&c)&&!c.cpu.active&&!c.ready&&!m.active&&m.live==2);
 assert(m.calls==detached_calls+1); /* only VMXOFF remains */
 assert(c.cpu.page==on_page&&c.vmcs.page==cs_page);
 unsigned stopped_calls=m.calls;
 assert(lvh_quiesce(&c)&&m.calls==stopped_calls&&m.live==2);
 assert(!lvh_open(&c,&ops,&ram,0x80000,0x400000)&&m.calls==stopped_calls);
 assert(lvh_close(&c)&&!m.active&&!m.live&&m.calls==stopped_calls);
 for(unsigned f=1;f<=steps;f++){reset();m.fail=f;assert(!lvh_open(&c,&ops,&ram,0x80000,0x400000));assert(!m.active&&!m.live&&!c.ready);}
 for(unsigned b=1;b<=2;b++){
  reset();assert(lvh_open(&c,&ops,&ram,0x80000,0x400000));m.block=b;
  assert(!lvh_detach_vmcs(&c)&&!c.vmcs.detached&&c.cpu.active&&m.live==2&&!c.ready);
  m.block=0;assert(lvh_detach_vmcs(&c)&&c.vmcs.detached&&m.active&&m.live==2);
  assert(lvh_close(&c)&&!m.live&&!m.active);
 }
 for(unsigned b=1;b<=4;b++){reset();assert(lvh_open(&c,&ops,&ram,0x80000,0x400000));m.block=b;assert(!lvh_close(&c));assert(m.live==2);assert(c.cpu.active==(b!=4));assert(!c.ready);m.block=0;assert(lvh_close(&c));assert(!m.live&&!m.active);}
 /* Primary VMCS lifetime can end before the physical CPU leaves VMX. */
 reset();assert(lvh_open(&c,&ops,&ram,0x80000,0x400000));
 assert(lvh_release_vmcs(&c)&&c.cpu.active&&m.active&&!c.ready);
 assert(!c.vmcs.page&&c.vmcs.detached&&m.live==1&&m.used[0]&&!m.used[1]);
 unsigned released_calls=m.calls;
 assert(!lvh_open(&c,&ops,&ram,0x80000,0x400000)&&m.calls==released_calls);
 assert(lvh_release_vmcs(&c)&&m.calls==released_calls&&m.live==1);
 m.block=3;assert(!lvh_close(&c)&&c.cpu.active&&m.live==1&&!c.vmcs.page);
 m.block=0;assert(lvh_close(&c)&&!m.active&&!m.live);
 for(unsigned b=1;b<=4;b++)if(b!=3){
  reset();assert(lvh_open(&c,&ops,&ram,0x80000,0x400000));m.block=b;
  assert(!lvh_release_vmcs(&c)&&m.active&&c.cpu.active&&m.live==2&&c.vmcs.page&&!c.ready);
  assert(c.vmcs.detached==(b==4));
  unsigned failed_calls=m.calls;
  m.block=0;assert(lvh_release_vmcs(&c)&&m.live==1&&!c.vmcs.page&&m.active);
  if(b==4)assert(m.calls==failed_calls); /* no repeated clear/invalidate */
  assert(lvh_close(&c)&&!m.active&&!m.live);
 }
 reset();assert(lvh_open(&c,&ops,&ram,0x80000,0x400000));
 c.quarantined=true;unsigned quarantine_calls=m.calls;
 assert(!lvh_release_vmcs(&c)&&m.calls==quarantine_calls&&m.live==2&&m.active);
 /* Test-only reconciliation; production callers may not clear quarantine. */
 c.quarantined=false;assert(lvh_close(&c)&&!m.live&&!m.active);
 reset();assert(!lvh_release_vmcs(&c)&&!m.calls);
 /* Hardware transitions do not allocate, free, program Guest state or stop
  * the CPU on a failed selection. The lifecycle owner chooses teardown. */
 assert(!vmx_cpu_enable(&c.cpu,&ops)&&!m.calls);
 assert(!vmx_vmcs_select(&c.cpu,&c.vmcs,&ops)&&!m.calls);
 for(unsigned fault=1;fault<=3;fault++){
  reset();c.owner=ops;c.vmcs.eptp=ram.eptp;
  c.cpu.page=alloc(0);c.vmcs.page=alloc(0);
  unsigned allocated=m.calls;m.fail=allocated+fault;
  bool enabled=vmx_cpu_enable(&c.cpu,&ops);
  assert(enabled==(fault!=1)&&c.cpu.active==enabled&&m.active==enabled);
  if(enabled){
   unsigned active_calls=m.calls;
   assert(!vmx_cpu_enable(&c.cpu,&ops)&&m.calls==active_calls);
   assert(!vmx_vmcs_select(&c.cpu,&c.vmcs,&ops));
   assert(c.cpu.active&&m.active&&!c.ready);
  }
  assert(m.calls==allocated+fault&&m.live==2&&!m.writes);
  m.fail=0;assert(lvh_close(&c)&&!m.active&&!m.live);
 }
 reset();c.owner=ops;c.vmcs.eptp=ram.eptp;
 c.cpu.page=alloc(0);c.vmcs.page=alloc(0);
 assert(vmx_cpu_enable(&c.cpu,&ops));
 assert(vmx_vmcs_select(&c.cpu,&c.vmcs,&ops)&&!c.ready&&!m.writes);
 assert(lvh_detach_vmcs(&c));unsigned cleared_calls=m.calls;
 assert(!vmx_vmcs_select(&c.cpu,&c.vmcs,&ops)&&m.calls==cleared_calls);
 assert(lvh_close(&c)&&!m.active&&!m.live);
 /* Recreate the primary VMCS without another VMXON/VMXOFF. */
 reset();assert(lvh_open(&c,&ops,&ram,0x80000,0x400000));
 assert(lvh_release_vmcs(&c));m.alloc=1;m.writes=0;
 uint64_t retained_cpu=c.cpu.page;unsigned before_rebind=m.calls;
 assert(!lvh_rebind_vmcs_roles(&c,&ram,0x90000,0x500000,0)&&m.calls==before_rebind);
 assert(lvh_rebind_vmcs_roles(&c,&ram,0x90000,0x500000,alloc_vmcs_role));
 unsigned rebind_steps=m.calls-before_rebind;
 assert(c.ready&&c.cpu.active&&c.cpu.page==retained_cpu&&m.active&&m.live==2);
 assert(value(0x6c14)==0x90000&&value(0x6c16)==0x500000);
 unsigned bound_calls=m.calls;
 assert(!lvh_rebind_vmcs(&c,&ram,0x90000,0x500000)&&m.calls==bound_calls);
 assert(lvh_close(&c)&&!m.active&&!m.live);
 for(unsigned f=1;f<=rebind_steps;f++){
  reset();assert(lvh_open(&c,&ops,&ram,0x80000,0x400000));
  assert(lvh_release_vmcs(&c));m.alloc=1;m.writes=0;
  retained_cpu=c.cpu.page;m.fail=m.calls+f;
  assert(!lvh_rebind_vmcs(&c,&ram,0x90000,0x500000));
  assert(!c.ready&&c.cpu.active&&m.active&&c.cpu.page==retained_cpu&&m.used[0]);
  m.fail=0;assert(lvh_release_vmcs(&c)&&m.live==1&&m.active&&!c.vmcs.page);
  m.alloc=1;m.writes=0;
  assert(lvh_rebind_vmcs(&c,&ram,0x90000,0x500000));
  assert(lvh_close(&c)&&!m.live&&!m.active);
 }
 printf("PASS retained CPU VMCS rebind: %u failure positions, cleanup and retry; no hardware\n",rebind_steps);
 reset();assert(lvh_open(&c,&ops,&ram,0x80000,0x400000));
 assert(lvh_release_vmcs(&c));
 uint64_t saved_page=ram.pages[0];ram.pages[0]=c.cpu.page;
 unsigned alias_calls=m.calls;
 assert(!lvh_rebind_vmcs(&c,&ram,0x90000,0x500000));
 assert(c.quarantined&&c.cpu.active&&m.live==1&&m.calls==alias_calls);
 assert(!lvh_close(&c)&&m.calls==alias_calls);
 /* Test-only reconciliation of the deliberately forged Guest ownership. */
 ram.pages[0]=saved_page;c.quarantined=false;
 assert(lvh_close(&c)&&!m.live&&!m.active);
 reset();ops.physical_bits=53;assert(!lvh_open(&c,&ops,&ram,0x80000,0x400000));assert(!m.calls);ops.physical_bits=36;assert(!lvh_open(&c,&ops,&ram,0x80001,0x400000));assert(!m.calls);
 printf("PASS reconstructed host VMCS model: %u open failure positions, clear/invept/off/free retention, host fields; no hardware\n",steps);return 0;
}
