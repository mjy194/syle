#include "../../hvpp/hv/abi/msr_list.h"
#include "../../hvpp/vm/vcpu/state.h"
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#define FW_CPU_COUNT 4
#define FW_CPU_CAPACITY 4
static _Alignas(4096) unsigned char pages[4][4096];
static unsigned pages_used,pages_freed,reads,enters;
static bool entry_ok=true;
static uint64_t registers[LVS_MSR_COUNT];
static uint64_t pmm_alloc_page(void){return (uintptr_t)pages[pages_used++];}
static int pmm_free_page(uint64_t p){(void)p;pages_freed++;return 1;}
static void *paging_phys_to_virt(uint64_t p){return (void*)(uintptr_t)p;}
static bool irq_write(void *x,uint32_t f,uint64_t v){(void)x;(void)f;(void)v;return true;}
static struct syle_msr_list win_lists[FW_CPU_CAPACITY];
static uint64_t page_alloc(void *ctx){(void)ctx;return pmm_alloc_page();}
static void *page_map(void *ctx,uint64_t page){(void)ctx;return paging_phys_to_virt(page);}
static bool win_bind_lists(unsigned id){
 const struct syle_msr_list_ops ops={0,page_alloc,page_map,irq_write};
 return syle_msr_list_bind_cpu(win_lists,FW_CPU_COUNT,id,&ops);
}
static unsigned index_of(uint32_t n){
 for(unsigned i=0;i<LVS_MSR_COUNT;i++)if(lvs_msr_ids[i]==n)return i;
 assert(0);return 0;
}
static bool get(void *c,uint32_t n,uint64_t *v){(void)c;reads++;*v=registers[index_of(n)];return true;}
static bool set(void *c,uint32_t n,uint64_t v){(void)c;registers[index_of(n)]=v;return true;}
static bool save(void *c,uint8_t *p){(void)c;memset(p,0,512);return true;}
static bool load(void *c,const uint8_t *p){(void)c;(void)p;return true;}
static bool enter(void *ctx){
 unsigned id=*(unsigned*)ctx;enters++;
 if(!entry_ok){for(unsigned i=0;i<LVS_MSR_COUNT;i++)registers[i]=1234;return false;}
 for(unsigned i=0;i<LVS_MSR_COUNT;i++)registers[i]+=id+1;
 return true;
}
int main(void){
 struct lvs_state s[2]={0};unsigned ids[]={0,1};
 for(unsigned id=0;id<2;id++){
  struct lvs_ops ops={&ids[id],save,load,get,set,enter};
  assert(lvs_init(&s[id])&&win_bind_lists(id));
  uint64_t guest_pa=0,host_pa=0;
  assert(syle_msr_list_info(&win_lists[id],&guest_pa,&host_pa));
  assert(guest_pa==win_lists[id].page&&host_pa==win_lists[id].page+offsetof(struct hv_msr_lists,host));
  for(unsigned i=0;i<LVS_MSR_COUNT;i++){
   assert(win_lists[id].active->guest[i].msr==lvs_msr_ids[i]);
   assert(win_lists[id].active->host[i].msr==lvs_msr_ids[i]);
   registers[i]=100+id;
  }
  for(unsigned n=0;n<2;n++)assert(lvs_run(&s[id],&ops)==LVS_EXIT);
  assert(!s[id].host_dirty&&s[id].guest_valid);
  for(unsigned i=0;i<LVS_MSR_COUNT;i++)assert(s[id].guest.msr[i]==2*(id+1)&&registers[i]==100+id);
 }
 assert(win_lists[0].page!=win_lists[1].page&&win_bind_lists(1)&&pages_used==2);
 entry_ok=false;
 for(unsigned i=0;i<LVS_MSR_COUNT;i++)registers[i]=789;
 struct lvs_ops ops={ids,save,load,get,set,enter};
 assert(lvs_run(&s[0],&ops)==LVS_ENTRY_FAILED&&!s[0].host_dirty);
 for(unsigned i=0;i<LVS_MSR_COUNT;i++)assert(registers[i]==789);
 assert(enters==5);
 assert(syle_msr_list_release_all(win_lists,FW_CPU_COUNT,pmm_free_page)&&pages_freed==2);
 puts("Windows VMX MSR lists: per-owner bind/info/release and entry-failure restore PASS");
}
