#include "../../hv/firmware_ramfb.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static uint8_t memory[4*1024*1024];static unsigned writes;static bool fail_write;
static bool owned(void*x,uint64_t a,uint64_t n){(void)x;return n&&a<sizeof memory&&n<=sizeof memory-a;}
static bool readmem(void*x,uint64_t a,void*p,unsigned n){if(!owned(x,a,n))return false;memcpy(p,memory+a,n);return true;}
static bool writemem(void*x,uint64_t a,const void*p,unsigned n){writes++;if(fail_write||!owned(x,a,n))return false;memcpy(memory+a,p,n);return true;}
static void put32(uint8_t*p,uint32_t v){for(unsigned i=0;i<4;i++)p[i]=(uint8_t)(v>>(24-i*8));}
static void put64(uint8_t*p,uint64_t v){put32(p,(uint32_t)(v>>32));put32(p+4,(uint32_t)v);}
static uint64_t read_le(const uint8_t*p,unsigned width){
 uint64_t value=0;for(unsigned i=0;i<width;i++)value|=(uint64_t)p[i]<<(8*i);return value;
}
static void descriptor(uint32_t ctl,uint32_t n,uint64_t a){put32(memory+0x1000,ctl);put32(memory+0x1004,n);put64(memory+0x1008,a);}
static bool trigger(struct frfb_state*s,struct ffc_state*f){uint64_t a=__builtin_bswap32(0x1000);return frfb_io(s,f,0x518,4,false,&a,0,readmem,writemem,owned);}
int main(void){
 struct ffc_state f={0};struct frfb_state s={0};assert(ffc_init(&f,FWM_RAM_SIZE,1));uint64_t a=1;
 assert(ffc_io(&f,0x510,2,false,&a));descriptor(2,4,0x2000);assert(trigger(&s,&f)&&memory[0x2000]==3&&s.transfers==1);
 a=0x19;assert(ffc_io(&f,0x510,2,false,&a));descriptor(2,4,0x2000);assert(trigger(&s,&f)&&memory[0x2003]==1);
 descriptor(2,64,0x2000);assert(trigger(&s,&f)&&memory[0x2003]==28&&!memcmp(memory+0x2008,"etc/ramfb",9));
 uint8_t*p=memory+0x3000;put64(p,0x10000);put32(p+8,0x34325258);put32(p+12,0);put32(p+16,800);put32(p+20,600);put32(p+24,3200);
 descriptor((0x20u<<16)|8|16,28,0x3000);assert(trigger(&s,&f)&&s.active&&s.config.address==0x10000&&s.config.width==800&&s.configurations==1);
 struct frfb_state original=s;unsigned before;
 const uint32_t bad[][2]={{16,27},{18,28},{1,28},{32,28},{2,65}};
 for(unsigned i=0;i<sizeof bad/sizeof*bad;i++){f.selector=0x20;f.cursor=0;descriptor(bad[i][0],bad[i][1],0x3000);before=writes;struct frfb_state next=s;assert(!trigger(&next,&f)&&writes==before&&!memcmp(&next,&original,sizeof s));}
 f.selector=0x20;f.cursor=0;put64(p,UINT64_MAX-16);descriptor(16,28,0x3000);before=writes;assert(!trigger(&s,&f)&&writes==before);
 descriptor(2,4,0x1000);assert(!trigger(&s,&f));
 descriptor(2,4,0x2000);f.selector=0;f.cursor=0;fail_write=true;assert(!trigger(&s,&f));fail_write=false;
 a=0;assert(frfb_io(&s,&f,0x514,4,true,&a,0,readmem,writemem,owned)&&a==0x554d4551);
 assert(!frfb_io(&s,&f,0x514,2,true,&a,0,readmem,writemem,owned));
 struct ffc_state dual={0};assert(ffc_init(&dual,FWM_RAM_SIZE,2));s=(struct frfb_state){0};
 descriptor((0x19u<<16)|10,196,0x3fc0);assert(trigger(&s,&dual));
 assert(memory[0x3fc3]==3&&!memcmp(memory+0x3fc0+76,"etc/acpi/tables",15));
 descriptor((0x21u<<16)|10,132,0x5000);assert(trigger(&s,&dual));
 assert(memory[0x5000]==16&&memory[0x5008]==76);
 const uint8_t *madt=memory+0x5010;unsigned sum=0;
 for(unsigned i=0;i<60;i++)sum+=madt[i];
 assert(!(sum&255)&&!memcmp(madt,"APIC",4)&&madt[4]==60);
 assert(madt[48]==1&&madt[55]==1&&madt[56]==1);
 const uint8_t *hpet=memory+0x5000+76;sum=0;
 for(unsigned i=0;i<56;i++)sum+=hpet[i];
 assert(!(sum&255)&&!memcmp(hpet,"HPET",4)&&hpet[4]==56&&hpet[46]==0xd0&&hpet[47]==0xfe);
 descriptor((0x22u<<16)|10,384,0x6ff0);assert(trigger(&s,&dual));
 assert(memory[0x6ff0]==1&&memory[0x7070]==2&&memory[0x7070+120]==8);
 assert(memory[0x70f0]==2&&memory[0x70f0+116]==8&&memory[0x70f0+120]==8);
 for(unsigned count=3;count<=FFC_MAX_CPUS;count++){
  struct ffc_state smp={0};
  unsigned madt_bytes=44+8*count, blob_bytes=FFC_ACPI_BYTES(count);
  assert(ffc_init(&smp,FWM_RAM_SIZE,count));
  descriptor((0x19u<<16)|10,196,0x8000);assert(trigger(&s,&smp));
  uint8_t size[4];put32(size,blob_bytes);
  assert(!memcmp(memory+0x8000+68,size,sizeof size));
  const unsigned blob=0x9ff0;
  descriptor((0x21u<<16)|10,blob_bytes+1,blob);assert(!trigger(&s,&smp));
  descriptor((0x21u<<16)|10,blob_bytes,blob);assert(trigger(&s,&smp));
  madt=memory+blob+16;hpet=madt+madt_bytes;
  assert(read_le(memory+blob,8)==16 && read_le(memory+blob+8,8)==16+madt_bytes &&
         read_le(madt+4,4)==madt_bytes);
  sum=0;for(unsigned i=0;i<madt_bytes;i++)sum+=madt[i];assert(!(sum&255));
  assert(!memcmp(hpet,"HPET",4));
  for(unsigned i=0;i<count;i++){
   const uint8_t *lapic=madt+44+8*i;
   assert(lapic[0]==0&&lapic[1]==8&&lapic[2]==i&&lapic[3]==i&&lapic[4]==1);
  }
 }
 struct ffc_state full={0};
 assert(!ffc_init_profile(&full,FWM_RAM_SIZE,1,(enum syle_acpi_profile)99)&&!full.ready);
 assert(ffc_init_profile(&full,FWM_RAM_SIZE,4,SYLE_ACPI_PROFILE_FULL_PC));
 assert(!ffc_init_profile(&full,FWM_RAM_SIZE,2,SYLE_ACPI_PROFILE_MINIMAL));
 descriptor((0x19u<<16)|10,SYLE_ACPI_WIN_DIRECTORY_BYTES,0x12000);
 assert(trigger(&s,&full)&&memory[0x12003]==3);
 descriptor((0x21u<<16)|10,full.win_tables_size,0x13000);
 assert(trigger(&s,&full)&&!memcmp(memory+0x13000,full.win_tables,full.win_tables_size));
 descriptor((0x22u<<16)|10,SYLE_ACPI_WIN_LOADER_BYTES,0x16000);
 assert(trigger(&s,&full)&&!memcmp(memory+0x16000,full.win_loader,SYLE_ACPI_WIN_LOADER_BYTES));
 struct ffc_state out_of_range={0};assert(!ffc_init(&out_of_range,FWM_RAM_SIZE,FFC_MAX_CPUS+1));
 puts("ramfb DMA: feature/directory/read/select/write config, BE, completion, bounds, overlap, invalid requests and partial write failure PASS");
}
