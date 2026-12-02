#include <stdbool.h>
#include <stdint.h>
#include <assert.h>
#include <stdio.h>
#define XHCI_DATA_PAGES 16u
static struct {
 uint8_t *scratch,*data_va[XHCI_DATA_PAGES];
 uint64_t scratch_pa,data_pa[XHCI_DATA_PAGES];
} xh;
static uint8_t pages[XHCI_DATA_PAGES+1][4096];
static unsigned calls,allocated,fail_at;
static bool alloc_low_page(uint64_t *pa,void **va){
 if(++calls==fail_at)return false;
 assert(allocated<XHCI_DATA_PAGES+1);
 *pa=(allocated+1u)*4096;*va=pages[allocated++];return true;
}
#include "buffers.inc"
int main(void){
 for(unsigned failure=1;failure<=XHCI_DATA_PAGES+1;failure++){
  xh=(__typeof__(xh)){0};calls=allocated=0;fail_at=failure;
  assert(!xhci_prepare_buffers()&&allocated==failure-1);
  uint8_t *scratch=xh.scratch,*saved[XHCI_DATA_PAGES];
  for(unsigned i=0;i<XHCI_DATA_PAGES;i++)saved[i]=xh.data_va[i];
  fail_at=0;assert(xhci_prepare_buffers()&&allocated==XHCI_DATA_PAGES+1);
  assert(!scratch||scratch==xh.scratch);
  for(unsigned i=0;i<XHCI_DATA_PAGES;i++){
   assert(xh.data_va[i]&&xh.data_pa[i]);
   assert(!saved[i]||saved[i]==xh.data_va[i]);
  }
  unsigned done=calls;assert(xhci_prepare_buffers()&&calls==done);
 }
 puts("xHCI DMA buffers: every partial allocation resumes without holes or duplicate allocation PASS");
}
