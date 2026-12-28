/* Exercise the same PRD construction, copy and completion paths as the
 * Windows fixture, substituting memory-backed controller registers. */
#include "../../include/syle/host_block.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static bool ready=true,failed,inject_error,direct_writes;
static uint64_t sectors=2048;
static uint32_t command_bits=1,table,lba;
static uint8_t status,ctl,opcode,count;
static uint8_t image[1048576];
static uint8_t in8(uint16_t p){return p==0xc002?status:p==0xc000?ctl:0;}
static void delay(void){}
static bool wait(bool drq){return !drq;}
static bool bad(void){failed=true;return false;}
static uint32_t pci_read(unsigned f){return f==0x20?0xc001:command_bits;}
static void pci_write(unsigned f,uint32_t v){assert(f==4);command_bits=v;}
static void out32(uint16_t p,uint32_t v){assert(p==0xc004);table=v;}
static void out8(uint16_t,uint8_t);
#include "../devices/virtio_blk/ata_piix_dma.inc"
void *krnl_dev_phys_to_virt(uint64_t p){return (void*)(uintptr_t)p;}
int krnl_dev_page_rw_wb(uint64_t p){return !(p&4095);}
static void out8(uint16_t p,uint8_t v){
 if(p==0x1f2)count=v;
 if(p==0x1f3)lba=v;
 if(p==0x1f4)lba|=(uint32_t)v<<8;
 if(p==0x1f5)lba|=(uint32_t)v<<16;
 if(p==0x1f7)opcode=v;
 if(p==0xc002)status&=~(v&6);
 if(p!=0xc000)return;
 ctl=v;if(!(v&1))return;
 assert(command_bits&4);assert(table==(uintptr_t)dma_prds);
 unsigned pos=0;
 for(unsigned i=0;i<sizeof dma_prds/sizeof *dma_prds;i++){
  struct piix_prd d=dma_prds[i];
  unsigned len=d.length_flags&65535;
  assert(d.address==(uintptr_t)(dma_bounce+pos)&&len&&len<=4096);
  assert((d.address&65535)+len<=65536);
  if(v&8){assert(opcode==0xc8);memcpy(dma_bounce+pos,image+512*lba+pos,len);}
  else{assert(opcode==0xca);memcpy(image+512*lba+pos,dma_bounce+pos,len);}
  pos+=len;if(d.length_flags>>31)break;
 }
 assert(pos==512u*count);status=inject_error?2:0;
}
int main(void){
 static uint8_t data[65536],back[65536];
 assert(dma_bind(0)&&!dma_port);
 assert(dma_bind(256)&&dma_port==0xc000);
 /* Read-only backing rejects writes before programming the controller. */
 data[0]=0x5a;
 assert(!dma_transfer(0,true,300,1,data));
 assert(!failed&&!table&&!opcode&&!ctl&&image[300*512]==0);
 assert(dma_transfer(0,false,300,1,back)&&back[0]==0);
 direct_writes=true;
 const unsigned cases[]={1,9,128};
 for(unsigned k=0;k<sizeof cases/sizeof *cases;k++){
  unsigned n=cases[k];
  for(unsigned i=0;i<n*512;i++)data[i]=(uint8_t)(i*31+n);
  assert(dma_transfer(0,true,300,n,data));
  memset(back,0,sizeof back);assert(dma_transfer(0,false,300,n,back));
  assert(!memcmp(data,back,n*512));
 }
 inject_error=true;memset(back,0x5a,sizeof back);
 assert(!dma_transfer(0,false,300,9,back)&&failed&&!(ctl&1)&&!(command_bits&4));
 assert(back[0]==0x5a);
 puts("PIIX DMA: read-only policy, single sector, split page, 64 KiB, directions and error fence PASS");
}
