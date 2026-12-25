/* Synchronous PIIX3 primary-channel DMA in the M2 Windows fixture.
 * The device only sees the kernel's identity-mapped bounce area and PRDT.
 * Each PRD spans at most one page, including the last partial transfer. */
#include "../../paging/paging.h"
struct piix_prd {uint32_t address,length_flags;};
static _Alignas(4096) struct piix_prd dma_prds[VRW_BATCH_SECTORS/8];
static _Alignas(4096) uint8_t dma_bounce[VRW_BATCH_SECTORS*512];
static uint16_t dma_port;
static bool dma_page(uintptr_t address){
 return address<=UINT32_MAX-4095&&paging_phys_to_virt(address)==(void*)address&&paging_page_rw_wb(address);
}
static bool dma_bind(uint16_t capabilities){
 uint32_t bar=pci_read(0x20);
 if(!(capabilities&(1u<<8))||(bar&15)!=1||bar<=0x100||bar>0xfff1)return true;
 if(!dma_page((uintptr_t)dma_prds))return false;
 for(unsigned i=0;i<sizeof dma_bounce;i+=4096)
  if(!dma_page((uintptr_t)(dma_bounce+i)))return false;
 uint16_t port=bar&0xfff0;
 if((in8(port)&1)||(in8(port+2)&1))return false;
 pci_write(4,(pci_read(4)&65535)|4);
 if(!(pci_read(4)&4))return false;
 dma_port=port;
 return true;
}
static bool dma_transfer(void *ctx,bool write,uint64_t lba,unsigned count,uint8_t *data){
 if(write&&!direct_writes)return false;
 (void)ctx;
 if(!data||!ready||failed||!dma_port||!count||count>VRW_BATCH_SECTORS||
    lba>=sectors||count>sectors-lba||!wait(false))return bad();
 unsigned bytes=count*512;
 for(unsigned off=0;off<bytes;off+=4096){
  unsigned left=bytes-off;
  dma_prds[off/4096]=(struct piix_prd){(uint32_t)(uintptr_t)(dma_bounce+off),
                               left<=4096?(left|UINT32_C(0x80000000)):4096};
 }
 if(write)__builtin_memcpy(dma_bounce,data,bytes);
 uint8_t direction=write?0:8;
 out8(dma_port,direction);
 out8(dma_port+2,(in8(dma_port+2)&0x60)|6);
 out32(dma_port+4,(uint32_t)(uintptr_t)dma_prds);
 out8(0x1f6,0xe0|(uint8_t)(lba>>24));delay();
 out8(0x1f2,count);out8(0x1f3,lba);out8(0x1f4,lba>>8);out8(0x1f5,lba>>16);
 out8(0x1f7,write?0xca:0xc8);
 out8(dma_port,direction|1);
 uint8_t status=0;
 for(unsigned i=0;i<1000000;i++){
  status=in8(dma_port+2);
  /* IDENTIFY left nIEN asserted. The primary channel can complete
   * without latching an IRQ in BM status. START sets ACTIVE, EOT clears
   * it; also verify the ATA terminal status before consuming data. */
  if((status&2)||!(status&1))break;
  __asm__ volatile("pause");
 }
 out8(dma_port,direction);
 if((status&3)||!wait(false)){
  pci_write(4,(pci_read(4)&65535)&~4u);
  return bad();
 }
 if(!write)__builtin_memcpy(data,dma_bounce,bytes);
 return true;
}
