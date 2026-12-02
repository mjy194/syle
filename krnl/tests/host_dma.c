#include "../../include/syle/host_dma.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static uint64_t tables[16][512];
static unsigned allocations,fail_at;
static uint64_t alloc_zero_page(uint64_t **out){
 unsigned n=++allocations;if(n==fail_at)return 0;
 assert(n<=16);memset(tables[n-1],0,sizeof tables[0]);*out=tables[n-1];return n*4096u;
}
#include "dma_impl.h"
static uint64_t *table(uint64_t entry){return tables[(entry>>12)-1];}
int main(void){
 uint64_t pages[1024];for(unsigned i=0;i<1024;i++)pages[i]=0x100000u+(uint64_t)i*8192;
 struct host_dma_range ranges[]={{0,pages,512},{UINT64_C(1)<<32,pages+512,512}};
 uint64_t pml4=99,pdpt=88;
 assert(build_slpt_shared(ranges,2,&pml4,&pdpt)&&allocations==6);
 uint64_t *root=table(pdpt),*low=table(table(root[0])[0]),*high=table(table(root[4])[0]);
 assert(table(pml4)[0]==(pdpt|3));
 assert(!root[1]&&!root[2]&&!root[3]&&!root[5]);
 for(unsigned i=0;i<512;i++){assert(low[i]==(pages[i]|3));assert(high[i]==(pages[i+512]|3));}
 for(unsigned failure=1;failure<=6;failure++){
  allocations=0;fail_at=failure;pml4=99;pdpt=88;
  assert(!build_slpt_shared(ranges,2,&pml4,&pdpt)&&pml4==99&&pdpt==88);
 }
 fail_at=0;allocations=0;
 assert(!dma_ranges_valid(0,2)&&!dma_ranges_valid(ranges,0));
 ranges[1].iova=0;assert(!dma_ranges_valid(ranges,2));
 ranges[1].iova=4096;assert(!dma_ranges_valid(ranges,2));
 ranges[1].iova=UINT64_C(8)<<30;assert(!dma_ranges_valid(ranges,2));
 ranges[1].iova=UINT64_C(1)<<32;
 ranges[1].page_count=511;assert(!dma_ranges_valid(ranges,2));
 ranges[1].page_count=SIZE_MAX;assert(!dma_ranges_valid(ranges,2));
 ranges[1].page_count=512;pages[1023]=0;
 assert(!build_slpt_shared(ranges,2,&pml4,&pdpt)&&!allocations);
 pages[1023]=4097;assert(!dma_ranges_valid(ranges,2));
 pages[1023]=UINT64_C(1)<<52;assert(!dma_ranges_valid(ranges,2));
 puts("DMA ranges: scattered pages, high IOVA, unmapped holes, invalid input before allocation and no partial root publication PASS");
}
