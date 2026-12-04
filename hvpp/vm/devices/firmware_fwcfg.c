#include "firmware_fwcfg.h"
#include "../../../hv/firmware_memory.h"
#include <stddef.h>
/* Explicit wire bytes, independent of host endianness. File directory is a
 * BE32 zero count, not an invented empty e820 memory map. */
static const uint8_t signature[]={0x51,0x45,0x4d,0x55};
#ifdef FFC_RAMFB
static const uint8_t revision[]={3,0,0,0};
#else
static const uint8_t revision[]={1,0,0,0}; /* DMA bit1 absent */
#endif
static const uint8_t ram_size[]={0,0,(uint8_t)(FWM_TOTAL_BYTES>>16),(uint8_t)(FWM_TOTAL_BYTES>>24),(uint8_t)(FWM_TOTAL_BYTES>>32),0,0,0};
#ifdef FFC_BOOT_MENU_DEFAULT
static const uint8_t boot_menu_default[]={0,0};
#endif
#ifdef FFC_RAMFB
static const uint8_t directory[68]={0,0,0,1,0,0,0,28,0,0x20,0,0,'e','t','c','/','r','a','m','f','b'};
/* OVMF installs checksum-valid ACPI tables referenced by table-loader's
 * ADD_POINTER records. The leading LE64 entries are blob-relative MADT and HPET pointers.
 * The legacy PIC remains the external interrupt controller. */
struct fw_file { uint8_t size_be[4],selector_be[2],reserved[2]; char name[56]; };
static const struct {
 uint8_t count[4];
 struct fw_file files[3];
} smp_directory={{0,0,0,3},{
 {{0,0,0,28},{0,0x20},{0},"etc/ramfb"},
 {{0,0,0,0},{0,0x21},{0},"etc/acpi/tables"},
 {{0,0,1,128},{0,0x22},{0},"etc/table-loader"}
}};
struct loader_allocate { uint8_t type[4];char file[56];uint8_t alignment[4],zone,pad[63]; };
struct loader_pointer { uint8_t type[4];char file[56],target[56];uint8_t offset[4],width,pad[7]; };
static const struct {struct loader_allocate allocate;struct loader_pointer madt,hpet;} smp_loader={
 {{1},"etc/acpi/tables",{16},1,{0}},
 {{2},"etc/acpi/tables","etc/acpi/tables",{0},8,{0}},
 {{2},"etc/acpi/tables","etc/acpi/tables",{8},8,{0}}
};
_Static_assert(sizeof smp_loader==384 && sizeof smp_directory==sizeof ((struct ffc_state*)0)->smp_directory,
               "fw_cfg wire layout");
static void put_be32(uint8_t *p,uint32_t value){
 for(unsigned i=0;i<4;i++)p[3-i]=(uint8_t)(value>>(8*i));
}
static void put_le(uint8_t *p,unsigned width,uint64_t value){
 for(unsigned i=0;i<width;i++)p[i]=(uint8_t)(value>>(8*i));
}
#ifndef SYLE_M2_WINDOWS
static const uint8_t madt_header[44]={
 'A','P','I','C',0,0,0,0,5,0,'S','Y','L','E',' ',' ',
 'S','Y','L','E',' ','S','M','P',1,0,0,0,'S','Y','L','E',1,0,0,0,
 0,0,0xe0,0xfe,1,0,0,0
};
static const uint8_t hpet_table[56]={
 'H','P','E','T',56,0,0,0,1,21,'S','Y','L','E',' ',' ',
 'S','Y','L','E','H','P','E','T',1,0,0,0,'S','Y','L','E',1,0,0,0,
 1,2,0x86,0x80,0,0,0,0,0,0,0xd0,0xfe,0,0,0,0,0,128,0,0
};
#endif
static const uint8_t ramfb[28]={0};
#endif
#ifndef FFC_RAMFB
static const uint8_t directory[]={0,0,0,0};
#endif
#ifdef FFC_NO_KERNEL_BLOBS
/* No externally supplied setup/kernel/initrd/cmdline payload in this profile. */
static const uint8_t no_blob_size[]={0,0,0,0}; /* LE32 */
#endif
#if defined(FFC_RAMFB) && defined(SYLE_M2_WINDOWS)
#include "firmware_windows_acpi.inc"
#endif
static const uint8_t*item(const struct ffc_state *s,uint16_t selector,size_t*n){
#ifdef FFC_RAMFB
#ifdef SYLE_M2_WINDOWS
 {
  if(selector==0x19){*n=sizeof win_directory;return s->smp_directory;}
  if(selector==0x21){*n=sizeof win_tables+sizeof s->cpu_ssdt_header+(8u+WIN_CPU_AML_BYTES)*s->cpu_count_le[0];return win_tables;}
  if(selector==0x22){*n=sizeof win_loader;return win_loader;}
 }
#endif
 if(s->cpu_count_le[0]>1){
  if(selector==0x19){*n=sizeof s->smp_directory;return s->smp_directory;}
  if(selector==0x21){*n=FFC_ACPI_BYTES(s->cpu_count_le[0]);return s->smp_tables;}
  if(selector==0x22){*n=sizeof smp_loader;return (const uint8_t*)&smp_loader;}
 }
#endif
 switch(selector){
 case 0:*n=sizeof signature;return signature;
 case 1:*n=sizeof revision;return revision;
 case 3:*n=sizeof ram_size;return ram_size;
 case 5:case 0xf:*n=sizeof s->cpu_count_le;return s->cpu_count_le;
 case 0x19:*n=sizeof directory;return directory;
#ifdef FFC_RAMFB
 case 0x20:*n=sizeof ramfb;return ramfb;
#endif
#ifdef FFC_BOOT_MENU_DEFAULT
 case 0xe:*n=sizeof boot_menu_default;return boot_menu_default;
#endif
#ifdef FFC_NO_KERNEL_BLOBS
 case 0x17:case 8:case 0xb:case 0x14:*n=sizeof no_blob_size;return no_blob_size;
#endif
 default:return 0;
 }
}
#ifdef SYLE_M2_WINDOWS
unsigned ffc_windows_table_limit(const struct ffc_state*s){
 size_t n=0;
 if(s->selector==0x19||s->selector==0x21||s->selector==0x22)(void)item(s,s->selector,&n);
 return (unsigned)n;
}
#endif
bool ffc_init(struct ffc_state*s,uint64_t ram_size,unsigned cpu_count){
 if(!s||s->ready||s->cursor||s->selector||ram_size!=FWM_RAM_SIZE||
    !cpu_count||cpu_count>FFC_MAX_CPUS)return false;
#ifndef FFC_RAMFB
 if(cpu_count>2)return false; /* The legacy probe has no ACPI file service. */
#endif
 *s=(struct ffc_state){.ready=true,.cpu_count_le={(uint8_t)cpu_count,0}};
#ifdef FFC_RAMFB
#ifdef SYLE_M2_WINDOWS
 {
  _Static_assert(sizeof win_tables-WIN_MADT_OFFSET==56,"MADT prefix");
  _Static_assert(sizeof win_directory==sizeof s->smp_directory,"directory size");
  uint8_t *madt=s->smp_tables;
  unsigned length=56+8*cpu_count;
  for(unsigned i=0;i<sizeof win_directory;i++)s->smp_directory[i]=win_directory[i];
  _Static_assert(sizeof win_ssdt==36+FFC_MAX_CPUS*WIN_CPU_AML_BYTES,"SSDT capacity");
  unsigned ssdt_length=36+cpu_count*WIN_CPU_AML_BYTES;
  put_le(s->cpu_ssdt_pointer,4,WIN_MADT_OFFSET+length);
  for(unsigned i=0;i<36;i++)s->cpu_ssdt_header[i]=win_ssdt[i];
  put_le(s->cpu_ssdt_header+4,4,ssdt_length);
  uint8_t checksum=0;
  for(unsigned i=0;i<ssdt_length;i++)checksum+=i<36?s->cpu_ssdt_header[i]:win_ssdt[i];
  s->cpu_ssdt_header[9]-=checksum;
  put_be32(s->smp_directory+offsetof(__typeof__(smp_directory),files[1].size_be),WIN_MADT_OFFSET+length+ssdt_length);
  for(unsigned i=0;i<56;i++)madt[i]=win_tables[WIN_MADT_OFFSET+i];
  put_le(madt+4,4,length);
  madt[46]=cpu_count;
  for(unsigned i=0;i<cpu_count;i++){
   uint8_t *cpu=madt+56+8*i;
   cpu[1]=8;cpu[2]=i;cpu[3]=i;cpu[4]=1;
  }
  uint8_t sum=0;
  for(unsigned i=0;i<length;i++)sum+=madt[i];
  madt[9]-=sum;
 }
#else
 if(cpu_count>1){
  const size_t size_offset=offsetof(__typeof__(smp_directory),files[1].size_be);
  const unsigned bytes=FFC_ACPI_BYTES(cpu_count),madt_size=sizeof madt_header+8*cpu_count;
  for(unsigned i=0;i<sizeof smp_directory;i++)s->smp_directory[i]=((const uint8_t*)&smp_directory)[i];
  put_be32(s->smp_directory+size_offset,bytes);
  uint8_t *madt=s->smp_tables+16;
  put_le(s->smp_tables,8,16);put_le(s->smp_tables+8,8,16+madt_size);
  for(unsigned i=0;i<sizeof madt_header;i++)madt[i]=madt_header[i];
  put_le(madt+4,4,madt_size);
  for(unsigned i=0;i<cpu_count;i++){
   uint8_t *cpu=madt+sizeof madt_header+8*i;
   cpu[1]=8;cpu[2]=i;cpu[3]=i;cpu[4]=1;
  }
  uint8_t sum=0;
  for(unsigned i=0;i<madt_size;i++)sum+=madt[i];
  madt[9]=(uint8_t)(0u-sum);
  for(unsigned i=0;i<sizeof hpet_table;i++)madt[madt_size+i]=hpet_table[i];
 }
#endif
#endif
 return true;
}
bool ffc_io(struct ffc_state*s,uint16_t port,unsigned width,bool input,uint64_t*rax){
 if(!s||!s->ready||!rax)return false;
 size_t n=0;
 if(port==0x510){
  uint16_t key=(uint16_t)*rax;
  if(input||width!=2||!item(s,key,&n))return false;
  s->selector=key;s->cursor=0;return true;
 }
 if(port!=0x511||!input||width!=1||s->cursor==UINT64_MAX)return false;
 const uint8_t*p=item(s,s->selector,&n);if(!p)return false;
 size_t index=s->cursor;
#if defined(FFC_RAMFB) && defined(SYLE_M2_WINDOWS)
 if(s->selector==0x21&&index<n){
  if(index>=12&&index<16){p=s->cpu_ssdt_pointer;index-=12;n=4;}
  else if(index>=WIN_MADT_OFFSET){
   size_t madt_size=56u+8u*s->cpu_count_le[0];
   index-=WIN_MADT_OFFSET;
   if(index<madt_size){p=s->smp_tables;n=madt_size;}
   else{
    index-=madt_size;
    p=index<36?s->cpu_ssdt_header:win_ssdt;
    n=36u+WIN_CPU_AML_BYTES*s->cpu_count_le[0];
   }
  }
 }
#endif
 uint8_t value=index<n?p[index]:0;
 s->cursor++;*rax=(*rax&~UINT64_C(255))|value;return true;
}
bool ffc_exit(struct ffc_state*s,uint64_t q,uint64_t*rax){
 unsigned size=q&7,width=size==3?4:size==1?2:size==0?1:0;
 if(!width||(q&UINT64_C(0xffffffff0000ffb0)))return false;
 return ffc_io(s,(uint16_t)(q>>16),width,!!(q&8),rax);
}
