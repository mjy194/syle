#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#define VTD_GSTS 1
#define VTD_GCMD 2
#define GSTS_ONE_SHOT_MASK 0x96ffffffu
#define PCI_PT_MAX_DEVS 2
#define VTD_MAX_PAGES 4
struct vtd_unit {bool enabled; void *regs; unsigned id;};
static struct {unsigned count; struct vtd_unit units[2]; unsigned page_count;uint64_t pages[VTD_MAX_PAGES];} vtd;
static unsigned allocs,frees;
static bool map_ok=true,alloc_ok=true;
static uint64_t free_failure;
static uint64_t page[512];
static uint64_t pmm_alloc_page(void){return alloc_ok?(uint64_t)++allocs*4096:0;}
static void *paging_phys_to_virt(uint64_t pa){(void)pa;return map_ok?page:0;}
static int pmm_free_page(uint64_t pa){frees++;return pa!=free_failure;}
#include "dma_pages.h"
static bool completion[2],quiesced;
static unsigned commands[2];
static struct {bool any_active;unsigned irqs_used;struct {bool active;} devs[2];} pt;
static uint32_t vrd32(struct vtd_unit *u,unsigned off){(void)u;assert(off==VTD_GSTS);return 1u<<31;}
static void vwr32(struct vtd_unit *u,unsigned off,uint32_t value){assert(off==VTD_GCMD&&!(value&(1u<<31)));commands[u->id]++;}
static bool vtd_wait_gsts(struct vtd_unit *u,uint32_t mask,uint32_t value){assert(mask==(1u<<31)&&!value);return completion[u->id];}
static bool pci_pt_quiesce_restart(void){return quiesced;}
#include "dma_shutdown.h"
#include "pci_shutdown.h"
int main(void){
 uint64_t *va=0;
 for(unsigned i=0;i<3;i++)assert(alloc_zero_page(&va));
 assert(vtd.page_count==3&&host_dma_active());
 vtd.count=2;
 vtd.units[0]=(struct vtd_unit){true,&vtd,0};vtd.units[1]=(struct vtd_unit){true,&vtd,1};
 pt.any_active=true;pt.irqs_used=2;pt.devs[0].active=pt.devs[1].active=true;
 assert(!pci_pt_shutdown()&&!commands[0]&&!commands[1]);
 quiesced=true;completion[0]=true;
 assert(!pci_pt_shutdown());
 assert(vtd.count==2&&!vtd.units[0].enabled&&vtd.units[1].enabled);
 assert(pt.any_active&&pt.devs[0].active&&pt.devs[1].active&&pt.irqs_used==2);
 assert(commands[0]==1&&commands[1]==1&&!frees);
 completion[1]=true;free_failure=8192;
 assert(!pci_pt_shutdown()&&vtd.page_count==2&&vtd.pages[1]==8192);
 assert(vtd.count==2&&pt.any_active&&pt.devs[0].active&&pt.irqs_used==2);
 assert(frees==2);free_failure=0;
 assert(pci_pt_shutdown()&&frees==4&&!vtd.page_count);
 assert(!vtd.count&&!pt.any_active&&!pt.devs[0].active&&!pt.devs[1].active&&!pt.irqs_used);
 assert(commands[0]==1&&commands[1]==2);
 assert(pci_pt_shutdown()&&commands[0]==1&&commands[1]==2);
 vtd.count=1;vtd.units[0]=(struct vtd_unit){true,0,0};
 assert(!host_dma_disable()&&vtd.count==1&&vtd.units[0].enabled);
 vtd.units[0].enabled=false;assert(host_dma_disable());
 map_ok=false;va=(void*)1;
 assert(!alloc_zero_page(&va)&&va==(void*)1&&vtd.page_count==1);
 free_failure=vtd.pages[0];assert(!host_dma_disable()&&vtd.page_count==1);
 free_failure=0;assert(host_dma_disable()&&!vtd.page_count&&!host_dma_active());
 map_ok=true;alloc_ok=false;assert(!alloc_zero_page(&va)&&!vtd.page_count);
 alloc_ok=true;
 for(unsigned i=0;i<VTD_MAX_PAGES;i++)assert(alloc_zero_page(&va));
 unsigned previous=allocs;assert(!alloc_zero_page(&va)&&allocs==previous);
 assert(host_dma_disable()&&!vtd.page_count&&!host_dma_active());
 puts("DMA teardown: quiescence gate, timeout retention, partial progress, retry and idempotent completion PASS");
}
