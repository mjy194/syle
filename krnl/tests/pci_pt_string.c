#include "../../hvpp/hv/pci_pt_access.h"
#include "../../hv/firmware_apic_exit.h"
#include "../../hv/firmware_mmio_memory.h"
#include "../../hv/guest_mmio_string.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
static bool ram_ok=true;
static unsigned reads,writes,last_width;static uint64_t ip,flags;
static uint8_t ram[64],device[64],insn[15]={0xf3,0xa5};
static const uint64_t src=UINT64_C(0xfffff98898feb000),dst=UINT64_C(0xffff828b4fb1e698),pa=UINT64_C(0x80011a000);
void log_text(const char *s){(void)s;}
void log_hex(uint64_t v){(void)v;}
void syle_diag_direct(void){}
bool fwm_owned_page(const struct firmware_memory *m,uint64_t p){(void)m;(void)p;return false;}
bool fwm_read_ram(struct firmware_memory *m,uint64_t a,void *b,size_t n){(void)m;(void)a;(void)b;(void)n;return false;}
size_t fmm_fetch(const struct fmm_memory *m,uint64_t a,uint8_t b[15]){(void)m;(void)a;memcpy(b,insn,15);return 15;}
bool fmm_device_access(const struct fmm_memory *m,uint64_t va,unsigned w,bool write,uint32_t reason,uint64_t q,uint64_t gla,uint64_t gpa,uint32_t v,uint64_t page){
 (void)m;(void)q;(void)page;(void)write;return reason==48&&!v&&va==gla&&gpa==pa+va-src&&va>=src&&va-src+w<=64;
}
bool fmm_prepare_ram_operand(const struct fmm_memory *m,uint64_t va,unsigned w,bool wr,uint8_t **out){
 (void)m;(void)wr;if(!ram_ok||va<dst||va-dst+w>64)return false;*out=ram+va-dst;return true;
}
static bool test_device_access(void *ctx,uint64_t a,unsigned w,bool io,bool write,uint64_t *v){
 (void)ctx;
 last_width=w;
 assert(!io&&a>=pa&&a-pa+w<=64);if(write){writes++;for(unsigned i=0;i<w;i++)device[a-pa+i]=*v>>(8*i);}
 else {reads++;*v=0;for(unsigned i=0;i<w;i++)*v|=(uint64_t)device[a-pa+i]<<(8*i);}return true;
}
static bool pic_write(void *ctx,uint32_t field,uint64_t value){(void)ctx;if(field==0x681e)ip=value;else if(field==0x6820)flags=value;else assert(0);return true;}
static bool test_validate(void *ctx,const struct fmm_memory *m,uint64_t va,unsigned w,bool write,
                          const struct fat_exit *e,uint64_t page){
 (void)ctx;
 return fmm_device_access(m,va,w,write,e->reason,e->qualification,e->linear,e->physical,e->vectoring,page);
}
static bool test_prepare_ram(void *ctx,const struct fmm_memory *m,uint64_t va,unsigned w,bool wr,uint8_t **out){
 (void)ctx;
 return fmm_prepare_ram_operand(m,va,w,wr,out);
}
static struct syle_pci_pt_failure pci_pt_failure;
static const struct syle_pci_pt_access_io test_io={
 .allow_string_mmio=true,.validate_mmio=test_validate,.prepare_ram_operand=test_prepare_ram,
 .device_access=test_device_access,.vmwrite=pic_write,
};
int main(void){
 static struct firmware_memory memory;struct fmm_memory m={.memory=&memory,.cs_ar=0x209b};
 struct fat_exit e={.reason=48,.rip=UINT64_C(0xfffff8035e5942c0),.qualification=0xd81,.dr7=0x400,.rflags=0x10286};
 uint64_t g[15]={0};g[2]=4;g[4]=src;g[5]=dst;g[0]=0x12345678;
 for(unsigned i=0;i<64;i++)device[i]=i+1;
 /* Exact captured REP MOVSD, RCX=4: each exit copies one dword and commits progress. */
 for(unsigned i=0;i<4;i++){
  e.linear=g[4];e.physical=pa+i*4;
  assert(syle_pci_pt_cpu_mmio(&pci_pt_failure,&m,&e,g,1,&test_io));assert(g[2]==3-i&&g[4]==src+(i+1)*4&&g[5]==dst+(i+1)*4);
  assert(ip==e.rip+(i==3?2:0)&&flags==0x286&&g[0]==0x12345678&&reads==i+1);
 }
 assert(!memcmp(ram,device,16));
 /* Rejected RAM destination must not touch MMIO or advance registers. */
 g[2]=4;g[4]=src;g[5]=dst;e.linear=src;e.physical=pa;ram_ok=false;
 assert(!syle_pci_pt_cpu_mmio(&pci_pt_failure,&m,&e,g,1,&test_io)&&reads==4&&g[2]==4&&g[4]==src);ram_ok=true;
 /* RAM -> MMIO and DF=1 use the same restart boundary. */
 g[2]=2;g[4]=dst+4;g[5]=src+4;e.linear=src+4;e.physical=pa+4;e.qualification=0xd82;e.rflags=0x686;
 ram[4]=0xab;assert(syle_pci_pt_cpu_mmio(&pci_pt_failure,&m,&e,g,1,&test_io)&&writes==1&&device[4]==0xab);
 assert(g[4]==dst&&g[5]==src&&g[2]==1&&ip==e.rip);
 struct guest_mmio_string plan;uint64_t r[16]={0};r[1]=1;r[6]=src;r[7]=dst;
 for(unsigned w=1;w<=8;w*=2){uint8_t b[3]={0xf3,0xa5,0};size_t n=2;
  if(w==1)b[1]=0xa4;else if(w==2||w==8){b[1]=w==2?0x66:0x48;b[2]=0xa5;n=3;}
  assert(guest_mmio_string_decode(b,n,e.rip,r,0,&plan)&&plan.width==w&&plan.next_rip==e.rip+n);
 }
 r[1]=0;assert(!guest_mmio_string_decode(insn,15,e.rip,r,0,&plan));r[1]=1;
 r[6]=src+4095;assert(!guest_mmio_string_decode(insn,15,e.rip,r,0,&plan));r[6]=src;
 assert(!guest_mmio_string_decode(insn,1,e.rip,r,0,&plan));
 assert(!guest_mmio_string_decode((uint8_t[]){0xf0,0xa5},2,e.rip,r,0,&plan));
 /* Captured MOVZX R8D,[RAX]: read only two bytes, clear upper R8, advance four bytes. */
 memcpy(insn,(uint8_t[]){0x44,0x0f,0xb7,0x00},4);
 e.linear=src;e.physical=pa;e.qualification=0xd81;e.rflags=0x10202;
 g[0]=src;g[7]=UINT64_MAX;device[0]=0x01;device[1]=0x80;device[2]=0xff;
 unsigned before=reads;
 assert(syle_pci_pt_cpu_mmio(&pci_pt_failure,&m,&e,g,8,&test_io));
 assert(reads==before+1 && last_width==2 && g[7]==0x8001 && g[0]==src);
 assert(ip==e.rip+4 && flags==0x202);
 /* Wrong exit address rejects before physical MMIO or register commit. */
 e.linear=src+4;before=reads;g[7]=UINT64_MAX;
 assert(!syle_pci_pt_cpu_mmio(&pci_pt_failure,&m,&e,g,8,&test_io) && reads==before && g[7]==UINT64_MAX);
 e.linear=src;
 /* Preserve unsupported MOVSX for the bounded EFI/screen tail. */
 memset(insn,0,15);insn[0]=0x0f;insn[1]=0xbf;insn[2]=0x01;
 unsigned old_reads=reads,old_writes=writes;
 assert(!syle_pci_pt_cpu_mmio(&pci_pt_failure,&m,&e,g,3,&test_io));
 assert(pci_pt_failure.stage==2 && pci_pt_failure.cpu==3 &&
        !strcmp(pci_pt_failure.reason,"decode") && pci_pt_failure.count==15 &&
        pci_pt_failure.bytes[1]==0xbf && pci_pt_failure.gpa==e.physical);
 syle_pci_pt_mmio_failed(&pci_pt_failure,0,&m,&e,&test_io);
 assert(pci_pt_failure.stage==2 && pci_pt_failure.cpu==3 &&
        !strcmp(pci_pt_failure.reason,"decode") && pci_pt_failure.bytes[1]==0xbf);
 syle_pci_pt_failure_tail(&pci_pt_failure,&test_io);
 assert(reads==old_reads && writes==old_writes);
 /* A later context failure must not retain old decoder bytes or reason. */
 e.entry_event=1;assert(!syle_pci_pt_cpu_mmio(&pci_pt_failure,&m,&e,g,4,&test_io));
 assert(pci_pt_failure.stage==1 && pci_pt_failure.cpu==4 &&
        !pci_pt_failure.reason && !pci_pt_failure.count);
 puts("PCI REP MOVS: captured read, single-element restart, DF, writes, widths and rejection PASS");
}
