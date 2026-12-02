#include "../../hv/firmware_vcpu_host.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct firmware_memory ram;
static struct lvh_context c;
struct mock {unsigned calls,fail,alloc,live,writes;bool used[2],active,cleared,invalidated;unsigned block;uint32_t enc[200];uint64_t val[200];_Alignas(4096) unsigned char page[2][4096];};
static struct mock m;
static bool tick(void){return ++m.calls!=m.fail;}
static bool capture(void*x,struct lvh_host*h){(void)x;if(!tick())return false;*h=(struct lvh_host){.cr0=0x80000033,.cr3=0x2000,.cr4=0x2620,.flags=2,.tr_base=0x8000,.gdt_base=0x9000,.idt_base=0xa000,.dr7=0x400,.tr_access=0x8b,.tr_limit=103,.cs=8,.ss=16,.ds=16,.es=16,.tr=24,.gdt_limit=39,.idt_limit=4095};return true;}
static bool rd(void*x,uint32_t n,uint64_t*v){(void)x;if(!tick())return false;switch(n){case 0x3a:*v=5;break;case 0x480:*v=1ull|(4096ull<<32)|(6ull<<50)|(1ull<<55);break;case 0x48d:case 0x48e:case 0x48f:case 0x490:case 0x48b:*v=0xffffffff00000000ull;break;case 0x48c:*v=(1ull<<6)|(1ull<<14)|(1ull<<20)|(1ull<<25);break;case 0x485:*v=5;break;case 0x486:*v=0x21;break;case 0x487:case 0x489:*v=0xffffffff;break;case 0x488:*v=0x2000;break;case 0x277:*v=0x0007040600070406;break;case 0xc0000080:*v=0x500;break;case 0xc0000100:case 0xc0000101:case 0x174:case 0x175:case 0x176:case 0x1d9:*v=0;break;default:assert(0);}return true;}
static unsigned idx(uint64_t p){assert(p==0x100000||p==0x101000);return (p-0x100000)/4096;}
static uint64_t alloc(void*x){(void)x;if(!tick())return 0;assert(m.alloc<2);unsigned i=m.alloc++;m.used[i]=true;m.live++;return 0x100000+i*4096;}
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
int main(void){
 ram.prepared=true;struct fwl_request r={128ull*1024*1024,65536,4096,36};
 assert(fwl_plan_build(&r,&ram.layout));ram.eptp=0x3000001e;
 assert(fwh_open(&c,&ops,&ram,0x80000,0x400000));unsigned steps=m.calls;
 assert(c.ready&&c.cpu.active&&m.live==2);assert(value(0x6c02)==0x2000&&value(0xc0c)==24&&value(0x6c16)==0x400000&&value(0x2c02)==0x500);
 assert(m.page[0][0]==1&&m.page[1][0]==1);assert(lvh_close(&c)&&!m.active&&!m.live);
 for(unsigned f=1;f<=steps;f++){reset();m.fail=f;assert(!fwh_open(&c,&ops,&ram,0x80000,0x400000));assert(!m.active&&!m.live&&!c.ready);}
 for(unsigned b=1;b<=4;b++){reset();assert(fwh_open(&c,&ops,&ram,0x80000,0x400000));m.block=b;assert(!lvh_close(&c));assert(m.live==2);assert(c.cpu.active==(b!=4));assert(!c.ready);m.block=0;assert(lvh_close(&c));assert(!m.live&&!m.active);}
 /* Primary VMCS lifetime can end before the physical CPU leaves VMX. */
 reset();assert(fwh_open(&c,&ops,&ram,0x80000,0x400000));
 assert(lvh_release_vmcs(&c)&&c.cpu.active&&m.active&&!c.ready);
 assert(!c.vmcs.page&&c.vmcs.detached&&m.live==1&&m.used[0]&&!m.used[1]);
 unsigned released_calls=m.calls;
 assert(!fwh_open(&c,&ops,&ram,0x80000,0x400000)&&m.calls==released_calls);
 assert(lvh_release_vmcs(&c)&&m.calls==released_calls&&m.live==1);
 m.block=3;assert(!lvh_close(&c)&&c.cpu.active&&m.live==1&&!c.vmcs.page);
 m.block=0;assert(lvh_close(&c)&&!m.active&&!m.live);
 for(unsigned b=1;b<=4;b++)if(b!=3){
  reset();assert(fwh_open(&c,&ops,&ram,0x80000,0x400000));m.block=b;
  assert(!lvh_release_vmcs(&c)&&m.active&&c.cpu.active&&m.live==2&&c.vmcs.page&&!c.ready);
  assert(c.vmcs.detached==(b==4));
  unsigned failed_calls=m.calls;
  m.block=0;assert(lvh_release_vmcs(&c)&&m.live==1&&!c.vmcs.page&&m.active);
  if(b==4)assert(m.calls==failed_calls); /* no repeated clear/invalidate */
  assert(lvh_close(&c)&&!m.active&&!m.live);
 }
 reset();assert(fwh_open(&c,&ops,&ram,0x80000,0x400000));
 c.quarantined=true;unsigned quarantine_calls=m.calls;
 assert(!lvh_release_vmcs(&c)&&m.calls==quarantine_calls&&m.live==2&&m.active);
 /* Test-only reconciliation; production callers may not clear quarantine. */
 c.quarantined=false;assert(lvh_close(&c)&&!m.live&&!m.active);
 reset();assert(!lvh_release_vmcs(&c)&&!m.calls);
 /* Recreate the primary VMCS without another VMXON/VMXOFF. */
 reset();assert(fwh_open(&c,&ops,&ram,0x80000,0x400000));
 assert(lvh_release_vmcs(&c));m.alloc=1;m.writes=0;
 uint64_t retained_cpu=c.cpu.page;unsigned before_rebind=m.calls;
 assert(fwh_rebind_vmcs(&c,&ram,0x90000,0x500000));
 unsigned rebind_steps=m.calls-before_rebind;
 assert(c.ready&&c.cpu.active&&c.cpu.page==retained_cpu&&m.active&&m.live==2);
 assert(value(0x6c14)==0x90000&&value(0x6c16)==0x500000);
 unsigned bound_calls=m.calls;
 assert(!fwh_rebind_vmcs(&c,&ram,0x90000,0x500000)&&m.calls==bound_calls);
 assert(lvh_close(&c)&&!m.active&&!m.live);
 for(unsigned f=1;f<=rebind_steps;f++){
  reset();assert(fwh_open(&c,&ops,&ram,0x80000,0x400000));
  assert(lvh_release_vmcs(&c));m.alloc=1;m.writes=0;
  retained_cpu=c.cpu.page;m.fail=m.calls+f;
  assert(!fwh_rebind_vmcs(&c,&ram,0x90000,0x500000));
  assert(!c.ready&&c.cpu.active&&m.active&&c.cpu.page==retained_cpu&&m.used[0]);
  m.fail=0;assert(lvh_release_vmcs(&c)&&m.live==1&&m.active&&!c.vmcs.page);
  m.alloc=1;m.writes=0;
  assert(fwh_rebind_vmcs(&c,&ram,0x90000,0x500000));
  assert(lvh_close(&c)&&!m.live&&!m.active);
 }
 printf("PASS retained CPU VMCS rebind: %u failure positions, cleanup and retry; no hardware\n",rebind_steps);
 reset();assert(fwh_open(&c,&ops,&ram,0x80000,0x400000));
 assert(lvh_release_vmcs(&c));
 unsigned slot=(unsigned)(((c.cpu.page>>12)*UINT64_C(11400714819323198485))>>(64-FWM_HASH_BITS));
 assert(!ram.owned_hash[slot]);ram.owned_hash[slot]=c.cpu.page;
 unsigned alias_calls=m.calls;
 assert(!fwh_rebind_vmcs(&c,&ram,0x90000,0x500000));
 assert(c.quarantined&&c.cpu.active&&m.live==1&&m.calls==alias_calls);
 assert(!lvh_close(&c)&&m.calls==alias_calls);
 /* Test-only reconciliation of the deliberately forged Guest ownership. */
 ram.owned_hash[slot]=0;c.quarantined=false;
 assert(lvh_close(&c)&&!m.live&&!m.active);
 /* CPU acquisition precedes any Guest; only VMXON owns a page. */
 reset();ram.prepared=false;
 assert(lvh_open_cpu(&c,&ops));unsigned cpu_steps=m.calls;
 assert(c.cpu.active&&!c.ready&&c.vmcs.detached&&!c.vmcs.page);
 assert(m.live==1&&!m.writes&&!m.cleared&&!m.invalidated);
 unsigned cpu_calls=m.calls;
 assert(!lvh_open_cpu(&c,&ops)&&m.calls==cpu_calls);
 m.block=1; /* A CPU-only close must not VMCLEAR or invalidate an EPT. */
 assert(lvh_close(&c)&&!m.live&&!m.active);
 ram.prepared=true;
 for(unsigned f=1;f<=cpu_steps;f++){
  reset();m.fail=f;
  assert(!lvh_open_cpu(&c,&ops)&&!c.ready&&!m.active&&!m.writes);
  assert(m.live==(c.cpu.page!=0)); /* No hidden free on partial acquisition. */
  m.fail=0;assert(lvh_close(&c)&&!m.live&&!m.active);
 }
 for(unsigned b=3;b<=4;b++){
  reset();assert(lvh_open_cpu(&c,&ops));m.block=b;
  assert(!lvh_close(&c)&&m.live==1&&c.cpu.page);
  assert(m.active==(b==3)&&c.cpu.active==(b==3));
  m.block=0;assert(lvh_close(&c)&&!m.live&&!m.active);
 }
 reset();assert(lvh_open_cpu(&c,&ops));
 retained_cpu=c.cpu.page;
 assert(fwh_rebind_vmcs(&c,&ram,0x90000,0x500000));
 assert(c.ready&&c.cpu.page==retained_cpu&&m.live==2);
 assert(lvh_release_vmcs(&c)&&c.cpu.active&&m.live==1);
 assert(lvh_close(&c)&&!m.live&&!m.active);
 printf("PASS Guest-independent CPU acquire: %u failure positions, retained pages, close retry and first VMCS bind; no hardware\n",cpu_steps);
 reset();ops.physical_bits=53;assert(!fwh_open(&c,&ops,&ram,0x80000,0x400000));assert(!m.calls);ops.physical_bits=36;assert(!fwh_open(&c,&ops,&ram,0x80001,0x400000));assert(!m.calls);
 printf("PASS firmware reset host VMCS model: %u open failure positions, clear/invept/off/free retention, host fields; no hardware\n",steps);return 0;
}
