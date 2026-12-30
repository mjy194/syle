#include "ata_pio.h"
#include "ata_identify.h"
static uint8_t batch_bytes[512u * VRW_BATCH_SECTORS];
static struct vrw_batch batch;
static bool ready,failed,direct_writes;static uint64_t sectors;
static uint8_t in8(uint16_t p){uint8_t v;__asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p):"memory");return v;}
static uint16_t in16(uint16_t p){uint16_t v;__asm__ volatile("inw %1,%0":"=a"(v):"Nd"(p):"memory");return v;}
static void out8(uint16_t p,uint8_t v){__asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p):"memory");}
static uint32_t pci_read(unsigned off){uint32_t v,a=0x80002800|off;__asm__ volatile("outl %0,%1"::"a"(a),"Nd"((uint16_t)0xcf8):"memory");__asm__ volatile("inl %1,%0":"=a"(v):"Nd"((uint16_t)0xcfc):"memory");return v;}
static void pci_write(unsigned off,uint32_t v){uint32_t a=0x80002800|off;__asm__ volatile("outl %0,%1"::"a"(a),"Nd"((uint16_t)0xcf8):"memory");__asm__ volatile("outl %0,%1"::"a"(v),"Nd"((uint16_t)0xcfc):"memory");}
static bool bad(void){failed=true;return false;}
static void delay(void){for(unsigned i=0;i<4;i++)(void)in8(0x3f6);}
static bool wait(bool drq){
 for(unsigned i=0;i<1000000;i++){
  uint8_t s=in8(0x1f7);if(!s||s==255)return bad();
  if(s&128)continue;
  if(s&0x21)return bad();
  if(drq?(s&8):!(s&8))return true;
 }
 return bad();
}
#ifdef SYLE_ATA_PIIX_DMA
static void out32(uint16_t port,uint32_t value){
 __asm__ volatile("outl %0,%1"::"a"(value),"d"(port):"memory");
}
#include "ata_piix_dma.inc"
#endif
static bool command(uint64_t lba,unsigned count,uint8_t cmd){
 if(!ready||failed||!count||count>VRW_BATCH_SECTORS||lba>=sectors||count>sectors-lba||lba>=0x10000000||!wait(false))return false;
 out8(0x1f6,0xe0|(uint8_t)(lba>>24));delay();
 out8(0x1f2,(uint8_t)count);out8(0x1f3,(uint8_t)lba);out8(0x1f4,(uint8_t)(lba>>8));out8(0x1f5,(uint8_t)(lba>>16));out8(0x1f7,cmd);delay();return wait(true);
}
static bool read_sector(void*x,uint64_t lba,uint8_t b[512]){
#ifdef SYLE_ATA_PIIX_DMA
 if(dma_port)return dma_transfer(x,false,lba,1,b);
#endif
 (void)x;if(!b||!command(lba,1,0x20))return bad();
 unsigned words=256;
 __asm__ volatile("cld; rep insw":"+D"(b),"+c"(words):"d"((uint16_t)0x1f0):"memory","cc");
 delay();return wait(false);
}
static bool write_sector(void*x,uint64_t lba,const uint8_t b[512]){
 if(!direct_writes)return false;
#ifdef SYLE_ATA_PIIX_DMA
 if(dma_port)return dma_transfer(x,true,lba,1,(uint8_t*)b);
#endif
 (void)x;if(!b||!command(lba,1,0x30))return bad();
 unsigned words=256;
 __asm__ volatile("cld; rep outsw":"+S"(b),"+c"(words):"d"((uint16_t)0x1f0):"memory","cc");
 delay();return wait(false);
}
/* One READ/WRITE MULTIPLE DRQ block per command. The requested count
 * never exceeds the negotiated block, including a short final block. */
static bool transfer(void *ctx,bool write,uint64_t lba,unsigned count,uint8_t *data){
 (void)ctx;
 if(write&&!direct_writes)return false;
 if(!data||count>batch.sectors||!command(lba,count,write?0xc5:0xc4))return bad();
 unsigned words=count*256;
 if(write)__asm__ volatile("cld; rep outsw":"+S"(data),"+c"(words):"d"((uint16_t)0x1f0):"memory","cc");
 else __asm__ volatile("cld; rep insw":"+D"(data),"+c"(words):"d"((uint16_t)0x1f0):"memory","cc");
 delay();return wait(false);
}
static bool flush(void*x){(void)x;if(!direct_writes)return false;if(!ready||failed||!wait(false))return bad();out8(0x1f7,0xe7);delay();return wait(false);}
bool syle_ata_bind(struct vrw_store*out,const struct host_block_policy *policy){
 if(!out||ready||failed||!host_block_policy_valid(policy)||policy->transport!=HOST_BLOCK_ATA)return false;
 if(pci_read(0)!=0x70108086||(pci_read(8)&0xffffff00)!=0x01018000)return bad();
 uint32_t c=pci_read(4)&65535;pci_write(4,(c&~4u)|0x401);if((pci_read(4)&0x405)!=0x401)return bad();
 uint32_t timing=pci_read(0x40);pci_write(0x40,timing|0x80008000u);if((pci_read(0x40)&0x80008000u)!=0x80008000u)return bad();
 out8(0x3f6,2);out8(0x1f6,0xa0);delay();out8(0x1f2,0);out8(0x1f3,0);out8(0x1f4,0);out8(0x1f5,0);out8(0x1f7,0xec);delay();if(!wait(true))return false;
 uint16_t id[256];for(unsigned i=0;i<256;i++)id[i]=in16(0x1f0);delay();if(!wait(false))return false;
 static const char serial[21]="SYLE-PERSIST-0001   ";
 for(unsigned i=0;i<20;i++){uint8_t v=(uint8_t)(id[10+i/2]>>((i&1)?0:8));if(v!=(uint8_t)serial[i])return bad();}
 if(!ata_identify_logical_512(id))return bad();
 sectors=(uint64_t)id[60]|((uint64_t)id[61]<<16);
 if((id[83]&(1u<<10))&&sectors!=((uint64_t)id[100]|((uint64_t)id[101]<<16)|
    ((uint64_t)id[102]<<32)|((uint64_t)id[103]<<48)))return bad();
 if(sectors!=policy->expected_sectors||sectors>0x0fffffff||!(id[49]&512)||(id[83]&0xc000)!=0x4000||!(id[83]&0x1000))return bad();
#ifdef SYLE_ATA_PIIX_DMA
 if(!dma_bind(id[49]))return bad();
 if(dma_port){
  batch.sectors=VRW_BATCH_SECTORS;batch.transfer=dma_transfer;batch.bytes=batch_bytes;
 }else
#endif
 {
  unsigned max=id[47]&255;
  if((id[47]>>8)==0x80&&max>=2){
   unsigned count=2;
   while(count*2<=max&&count*2<=VRW_BATCH_SECTORS)count*=2;
   out8(0x1f2,(uint8_t)count);out8(0x1f7,0xc6);delay();
   if(!wait(false))return false;
   batch.sectors=count;batch.transfer=transfer;batch.bytes=batch_bytes;
  }
 }
 direct_writes=policy->persistent;
 ready=true;*out=(struct vrw_store){0,sectors,read_sector,write_sector,flush,batch.sectors?&batch:0};return true;
}

bool syle_ata_probe_kvm_sectors(uint64_t *out_sectors){
 if(!out_sectors||ready||failed)return false;
 if(pci_read(0)!=0x70108086||(pci_read(8)&0xffffff00)!=0x01018000)return false;
 uint32_t c=pci_read(4)&65535;pci_write(4,(c&~4u)|0x401);if((pci_read(4)&0x405)!=0x401)return false;
 uint32_t timing=pci_read(0x40);pci_write(0x40,timing|0x80008000u);if((pci_read(0x40)&0x80008000u)!=0x80008000u)return false;
 out8(0x3f6,2);out8(0x1f6,0xa0);delay();out8(0x1f2,0);out8(0x1f3,0);out8(0x1f4,0);out8(0x1f5,0);out8(0x1f7,0xec);delay();
 if(!wait(true))return false;
 uint16_t id[256];for(unsigned i=0;i<256;i++)id[i]=in16(0x1f0);delay();if(!wait(false))return false;
 static const char serial[21]="SYLE-PERSIST-0001   ";
 for(unsigned i=0;i<20;i++){uint8_t v=(uint8_t)(id[10+i/2]>>((i&1)?0:8));if(v!=(uint8_t)serial[i])return false;}
 if(!ata_identify_logical_512(id))return false;
 uint64_t s=(uint64_t)id[60]|((uint64_t)id[61]<<16);
 if((id[83]&(1u<<10))&&s!=((uint64_t)id[100]|((uint64_t)id[101]<<16)|
    ((uint64_t)id[102]<<32)|((uint64_t)id[103]<<48)))return false;
 if(!s||s>0x0fffffff||!(id[49]&512)||(id[83]&0xc000)!=0x4000||!(id[83]&0x1000))return false;
 *out_sectors=s;return true;
}
bool syle_ata_close(void){
 if(failed)return false;
 if(!ready)return true;
 if(direct_writes&&!flush(0))return false;
#ifdef SYLE_ATA_PIIX_DMA
 if(dma_port){
  if((in8(dma_port)&1)||(in8(dma_port+2)&1))return bad();
  pci_write(4,(pci_read(4)&65535)&~4u);
  if(pci_read(4)&4)return bad();
  dma_port=0;
 }
#endif
 ready=false;direct_writes=false;sectors=0;batch.sectors=0;batch.transfer=0;batch.bytes=0;return true;
}
