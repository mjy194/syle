#include "../../hvpp/hv/host_mp.h"
#include "../../hvpp/hv/vmx/cpu_native.h"
#include "../core/instance.h"
#include <assert.h>
#include <stdio.h>
static struct firmware_host_pool host_pool;
static struct {struct {bool owned;} control;struct {struct {bool host_dirty;} state;struct lvn_context native;} bsp;} firmware_vm;
struct host_context {unsigned token;};
struct stats {uint64_t allocated_pages;};
static unsigned calls,fail,depth;static uint64_t pages=100;
static bool tick(void){return ++calls!=fail;}
static struct host_context fmg_enter(void){assert(!depth);depth=1;return (struct host_context){7};}
static void fmg_leave(struct host_context *s){assert(depth==1&&s->token==7);depth=0;}
static struct stats pmm_get_stats(void){return (struct stats){pages};}
static const struct sg_memory_ops memory_ops={0};
static bool bind_cpu(struct lvb_context *b){if(!tick())return false;b->bound=true;return true;}
bool lvb_bind(struct lvb_context *b,const struct sg_memory_ops *m,struct lvh_ops *o){(void)m;(void)o;return bind_cpu(b);}
bool lvb_bind_owned(struct lvb_context *b,const struct sg_memory_ops *m,struct lvh_ops *o,bool ap){(void)ap;return lvb_bind(b,m,o);}
bool lvb_is_owner(const struct lvb_context *b){return b->bound;}
static bool enable(void){host_pool.bsp.control.vmxe_changed=true;return tick();}
bool lvh_open_cpu(struct lvh_context *h,const struct lvh_ops *o){
 (void)o;h->cpu.page=++pages;h->vmcs.detached=true;
 if(!tick())return false;
 h->cpu.active=true;return true;
}
static bool close_session(struct firmware_cpu_session *s){
 if(!tick())return false;
 if(s->host.cpu.page)pages--;
 *s=(struct firmware_cpu_session){0};return true;
}
static bool close_bsp_cpu(void){return close_session(&host_pool.bsp);}
#ifdef SYLE_HOST_PARALLEL
#define FMP_HOST_CPUS host_pool.count
bool fmp_call(unsigned id,enum fmp_operation op,uint64_t a,uint64_t b){
 (void)a;(void)b;assert(depth&&id&&id<host_pool.count);
 struct firmware_cpu_session *s=&host_pool.aps[id-1].session;
 if(op==FMP_ACQUIRE){
  s->backend.bound=true;s->control.vmxe_changed=true;s->host.cpu.page=++pages;
  if(!tick())return false;
  s->host.cpu.active=true;return true;
 }
 assert(op==FMP_CLOSE);return close_session(s);
}
#endif
static void fatal(void){assert(!"unexpected fatal");}
static void enter(void *ctx){*(struct host_context *)ctx=fmg_enter();}
static void leave(void *ctx){fmg_leave(ctx);}
static uint64_t allocated(void *ctx){(void)ctx;return pmm_get_stats().allocated_pages;}
static bool reset_bsp(void *ctx){(void)ctx;return firmware_cpu_reset_closed(&host_pool.bsp);}
static bool open_bsp(void *ctx){
 (void)ctx;
#ifdef SYLE_HOST_PARALLEL
 if(!lvb_bind_owned(&host_pool.bsp.backend,&memory_ops,&host_pool.bsp.ops,false))return false;
#else
 if(!lvb_bind(&host_pool.bsp.backend,&memory_ops,&host_pool.bsp.ops))return false;
#endif
 return enable()&&lvh_open_cpu(&host_pool.bsp.host,&host_pool.bsp.ops);
}
#ifdef SYLE_HOST_PARALLEL
static bool fmp_acquire(void *ctx,unsigned id){(void)ctx;return fmp_call(id,FMP_ACQUIRE,0,0);}
static bool needs_close(void *ctx,unsigned id){
 (void)ctx;const struct firmware_cpu_session *s=&host_pool.aps[id-1].session;
 return s->backend.bound||s->control.vmxe_changed;
}
static bool fmp_close(void *ctx,unsigned id){(void)ctx;return fmp_call(id,FMP_CLOSE,0,0);}
#endif
static bool close_bsp(void *ctx){(void)ctx;return close_bsp_cpu();}
/* Model privileged CPU leaf operations, keeping the real generic lifecycle and
 * the actual production admission gate. No mock executes VMX instructions. */
int syle_host_mp_cpus(bool acquire,const struct sg_memory_ops *mem,struct lvn_context *bsp,
                     bool dirty,void (*on_fatal)(void)){
 assert(mem==&memory_ops&&bsp==&firmware_vm.bsp.native&&!dirty&&on_fatal==fatal);
 struct host_context saved;
 const struct syle_host_pool_ops ops={
  .ctx=&saved,.enter=enter,.leave=leave,.allocated_pages=allocated,.reset_bsp_closed=reset_bsp,
  .bind_and_open_bsp=open_bsp,.close_bsp=close_bsp,
#ifdef SYLE_HOST_PARALLEL
  .acquire_ap=fmp_acquire,.ap_needs_close=needs_close,.close_ap=fmp_close,
#endif
 };
#ifdef SYLE_HOST_PARALLEL
 const unsigned count=host_pool.count;
#else
 const unsigned count=1;
#endif
 return acquire?syle_host_pool_acquire_cpus(&host_pool.resources,&ops,count):
                syle_host_pool_release_cpus(&host_pool.resources,&ops,count);
}
static int change_cpus(void *ctx,bool acquire){
 const struct syle_host_pool_admission admission={
  &host_pool,firmware_vm.control.owned,firmware_vm.bsp.state.host_dirty,&memory_ops,&firmware_vm.bsp.native,
  fatal,syle_host_mp_cpus,
 };
 return syle_host_pool_change_resources(&admission,ctx,acquire);
}
static int fmg_acquire_cpus(void *ctx){return change_cpus(ctx,true);}
static int fmg_release_cpus(void *ctx){return change_cpus(ctx,false);}
static const struct hv_instance_resources fmg_resources={fmg_acquire_cpus,fmg_release_cpus};
static void setup(void){
 assert(!depth&&pages==100);
 host_pool=(struct firmware_host_pool){0};firmware_vm.control.owned=false;
 firmware_vm.bsp.state.host_dirty=false;calls=fail=0;
#ifdef SYLE_HOST_PARALLEL
 host_pool.count=3;
#endif
}
int main(void){
 setup();assert(!fmg_resources.acquire(&host_pool));unsigned steps=calls;
 assert(!depth&&host_pool.resources.resources_started&&host_pool.resources.resources_ready&&pages>100);
 unsigned before=calls;assert(fmg_resources.acquire(&host_pool)&&calls==before);
 firmware_vm.control.owned=true;assert(fmg_resources.release(&host_pool)&&calls==before);
 firmware_vm.control.owned=false;firmware_vm.bsp.state.host_dirty=true;
 assert(fmg_resources.release(&host_pool)&&calls==before);
 firmware_vm.bsp.state.host_dirty=false;
 assert(!fmg_resources.release(&host_pool)&&pages==100&&!host_pool.resources.resources_started);
 unsigned release_steps=calls-before;
 assert(!fmg_resources.release(&host_pool)&&calls==before+release_steps);
 for(unsigned f=1;f<=steps;f++){
  setup();fail=f;assert(fmg_resources.acquire(&host_pool));
  assert(!depth&&host_pool.resources.resources_started&&!host_pool.resources.resources_ready);
  fail=0;assert(!fmg_resources.release(&host_pool)&&pages==100);
 }
 for(unsigned f=1;f<=release_steps;f++){
  setup();assert(!fmg_resources.acquire(&host_pool));fail=calls+f;
  assert(fmg_resources.release(&host_pool)&&host_pool.resources.resources_started&&!host_pool.resources.resources_ready&&!depth);
  fail=0;assert(!fmg_resources.release(&host_pool)&&pages==100);
 }
 setup();assert(!fmg_resources.acquire(&host_pool));pages++;
 assert(fmg_resources.release(&host_pool)&&host_pool.resources.resources_started);
 pages--;assert(!fmg_resources.release(&host_pool)&&!host_pool.resources.resources_started);
 puts("firmware instance resources: acquire/close ordering, partial failure retention, VM exclusion, page balance and retry PASS");
}
