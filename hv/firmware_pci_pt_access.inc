#include "arch/x86/vmx/io_instruction.h"
static struct {
 unsigned stage,cpu;
 const char *reason;
 uint64_t rip,gpa;
 uint8_t bytes[15];size_t count;
} pci_pt_failure;
#ifdef SYLE_WINDOWS_GUEST
static void pci_pt_failure_tail(void){
 if(!pci_pt_failure.stage)return;
 log_text("PCI_PT.FAILURE_TAIL stage=");log_hex(pci_pt_failure.stage);
 log_text(" cpu=");log_hex(pci_pt_failure.cpu);
 log_text(" rip=");log_hex(pci_pt_failure.rip);
 log_text(" gpa=");log_hex(pci_pt_failure.gpa);
 if(pci_pt_failure.reason){log_text(" reason=");log_text(pci_pt_failure.reason);log_text("\n");}
 log_text(" fetched=");log_hex(pci_pt_failure.count);
 for(size_t i=0;i<pci_pt_failure.count;i++){log_text(" byte=");log_hex(pci_pt_failure.bytes[i]);}
}
#endif
static void pci_pt_log_walk(const struct fmm_memory *m,uint64_t address,const char *path){
#ifdef SYLE_WINDOWS_GUEST
 uint64_t table=m->cr3&WIN_PHYS_PAGE_MASK;
 for(unsigned level=0;level<4;level++){
  uint64_t slot=table+((address>>(39-level*9))&511)*8,entry;
  if(!fwm_ram_range(slot,8)||!fwm_owned_page(m->memory,m->memory->ram[fwm_ram_index(slot)])||
     !fwm_read_ram(m->memory,slot,&entry,8)){
   log_text("PCI_PT.PTE_UNREADABLE path=");log_text(path);log_text(" slot=");log_hex(slot);log_text("\n");break;
  }
  log_text("PCI_PT.PTE path=");log_text(path);log_text(" address=");log_hex(address);log_text(" level=");log_hex(level);log_text(" slot=");log_hex(slot);
  log_text(" entry=");log_hex(entry);log_text("\n");
  if(!(entry&1)||(entry&128)||level==3)break;
  table=entry&WIN_PHYS_PAGE_MASK;
 }
#else
 (void)m;(void)address;(void)path;
#endif
}
/* Failure-only diagnostics: no physical device reads and only owned guest RAM. */
static bool pci_pt_mmio_failed(unsigned stage,const struct fmm_memory *m,const struct fat_exit *e){
 if(stage){
  pci_pt_failure.stage=stage;pci_pt_failure.rip=e->rip;pci_pt_failure.gpa=e->physical;
 }
 console_sample_quiet=false;
 observation_deferred=false;
 log_text("PCI_PT.MMIO_FAILED stage=");log_hex(stage);
 log_text(" rip=");log_hex(e->rip);log_text(" gla=");log_hex(e->linear);
 log_text(" gpa=");log_hex(e->physical);log_text(" qual=");log_hex(e->qualification);
 log_text(" cr3=");log_hex(m->cr3);log_text(" cs_ar=");log_hex(m->cs_ar);
 log_text(" dr7=");log_hex(e->dr7);log_text(" event=");log_hex(e->entry_event);
 log_text(" blocking=");log_hex(e->blocking);log_text(" debug=");log_hex(e->pending_debug);
 log_text(" ds=");log_hex(e->ds_base);log_text(" es=");log_hex(e->es_base);
 log_text(" ss=");log_hex(e->ss_base);log_text("\n");
 pci_pt_log_walk(m,e->linear,"data");
 return false;
}
/* Preserve the actual failing vCPU instruction, not the BSP failure snapshot. */
static bool pci_pt_instruction_failed(const char *reason,unsigned cpu,const struct fmm_memory *m,
 const struct fat_exit *e,const uint64_t regs[16],const uint8_t *bytes,size_t n,
 const struct guest_mmio_mov *mov){
 pci_pt_mmio_failed(2,m,e);
 pci_pt_failure.reason=reason;
 pci_pt_failure.count=n<15?n:15;
 for(size_t i=0;i<pci_pt_failure.count;i++)pci_pt_failure.bytes[i]=bytes[i];
 log_text("PCI_PT.INSTRUCTION_FAILED reason=");log_text(reason);
 log_text(" cpu=");log_hex(cpu);log_text(" fetched=");log_hex(n);
 log_text(" fetch_short=");log_hex(n<15);log_text("\n");
 for(size_t i=0;i<n;i++){
  log_text("PCI_PT.INSN_BYTE offset=");log_hex(i);log_text(" value=");log_hex(bytes[i]);log_text("\n");
 }
 static const char *const names[]={"rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi",
  "r8","r9","r10","r11","r12","r13","r14","r15"};
 for(unsigned i=0;i<16;i++){
  log_text("PCI_PT.REG name=");log_text(names[i]);log_text(" value=");log_hex(regs[i]);log_text("\n");
 }
 log_text("PCI_PT.INSTRUCTION_STATE cr0=");log_hex(m->cr0);log_text(" cr4=");log_hex(m->cr4);
 log_text(" efer=");log_hex(m->efer);log_text(" cs_base=");log_hex(m->cs_base);
 log_text(" cs_selector=");log_hex(m->cs_selector);log_text(" rflags=");log_hex(e->rflags);log_text("\n");
 if(mov){
  log_text("PCI_PT.DECODED width=");log_hex(mov->width);log_text(" write=");log_hex(mov->write);
  log_text(" linear=");log_hex(mov->linear);log_text(" next_rip=");log_hex(mov->next_rip);log_text("\n");
 }
 pci_pt_log_walk(m,e->rip,"instruction");
 if(n<15&&(e->rip&4095)>4096-15&&e->rip<=UINT64_MAX-14)
  pci_pt_log_walk(m,(e->rip+14)&~UINT64_C(4095),"instruction_next_page");
 return false;
}
#include "guest_mmio_string.h"
#ifdef SYLE_WINDOWS_GUEST
static bool pci_pt_string_mmio(const struct fmm_memory *m,const struct fat_exit *e,
 uint64_t g[15],const struct guest_mmio_string *s){
 bool write=!!(e->qualification&2);
 uint64_t device=write?s->dest:s->source,ram=write?s->source:s->dest;
 if(!(m->cs_ar&(1u<<13))||(e->physical&(s->width-1))||
    !fmm_device_access(m,device,s->width,write,e->reason,e->qualification,
     e->linear,e->physical,e->vectoring,e->physical&~UINT64_C(4095)))return pci_pt_mmio_failed(3,m,e);
 uint8_t *bytes;
 /* Pin RAM before the device read/write so a rejected operand has no device effects. */
 if(!fmm_prepare_ram_operand(m,ram,s->width,!write,&bytes))return pci_pt_mmio_failed(5,m,e);
 uint64_t value=0;
 if(write)for(unsigned i=0;i<s->width;i++)value|=(uint64_t)bytes[i]<<(i*8);
 if(!pci_pt_access(e->physical,s->width,false,write,&value))return pci_pt_mmio_failed(4,m,e);
 if(!write)for(unsigned i=0;i<s->width;i++)bytes[i]=(uint8_t)(value>>(i*8));
 g[4]=s->next_source;g[5]=s->next_dest;g[2]=s->count;
 /* Leave RIP at REP until RCX reaches zero. Hardware can interrupt between elements. */
 return (!(e->rflags&0x10000)||pic_write(0,0x6820,e->rflags&~UINT64_C(0x10000)))&&
        pic_write(0,0x681e,s->next_rip);
}
#endif
/* All callers run in the serialized exit coordinator. Validate guest paging
 * and instruction evidence before touching physical MMIO or MSI-X shadows. */
static bool pci_pt_cpu_mmio(const struct fmm_memory *m,const struct fat_exit *e,uint64_t g[15],unsigned cpu){
 pci_pt_failure=(__typeof__(pci_pt_failure)){.cpu=cpu};
 static const unsigned indices[]={0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 if(e->ds_base||e->es_base||e->ss_base||e->entry_event||e->vectoring||
    (e->blocking&~UINT64_C(8))||e->pending_debug||e->dr7!=0x400)return pci_pt_mmio_failed(1,m,e);
 uint64_t regs[16];for(unsigned i=0;i<16;i++)regs[i]=i==4?e->rsp:g[indices[i]];
 uint8_t bytes[15];size_t n=fmm_fetch(m,e->rip,bytes);
#ifdef SYLE_WINDOWS_GUEST
 struct guest_mmio_string string;
 if(guest_mmio_string_decode(bytes,n,e->rip,regs,e->rflags,&string))
  return pci_pt_string_mmio(m,e,g,&string);
#endif
 struct guest_mmio_mov mov;
 if(!n)return pci_pt_instruction_failed("fetch",cpu,m,e,regs,bytes,n,0);
 if(!guest_mmio_mov_decode(bytes,n,e->rip,regs,&mov))
  return pci_pt_instruction_failed("decode",cpu,m,e,regs,bytes,n,0);
 if(e->physical&(mov.width-1))
  return pci_pt_instruction_failed("alignment",cpu,m,e,regs,bytes,n,&mov);
 uint64_t page=e->physical&~UINT64_C(4095);
#ifdef SYLE_WINDOWS_GUEST
 if(!fmm_device_access(m,mov.linear,mov.width,mov.write,e->reason,e->qualification,
                       e->linear,e->physical,e->vectoring,page))return pci_pt_mmio_failed(3,m,e);
#else
 if(!fmm_validate(m,mov.linear,mov.width,mov.write,e->reason,e->qualification,
                  e->linear,e->physical,e->vectoring,page,4096))return pci_pt_mmio_failed(3,m,e);
#endif
 uint64_t value=mov.store_value;
 if(!pci_pt_access(e->physical,mov.width,false,mov.write,&value))return pci_pt_mmio_failed(4,m,e);
 if(!mov.write){
  uint64_t updated;
  if(!guest_mmio_mov_load_value(&mov,regs[mov.reg],value,&updated))return false;
  if(mov.reg==4){if(!pic_write(0,0x681c,updated))return false;}
  else g[indices[mov.reg]]=updated;
 }
 return (!(e->rflags&0x10000)||pic_write(0,0x6820,e->rflags&~UINT64_C(0x10000)))&&
         pic_write(0,0x681e,mov.next_rip);
}
static bool pci_pt_cpu_io(uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 uint8_t bytes[15];size_t n=io_instruction_fetch(rip,bytes);
 unsigned port=(q>>16)&0xffff,size=q&7,width=size==3?4:size==1?2:1;
 if(!vmx_scalar_io_encoding(q,len,bytes,n)||(!(q&64)&&(uint16_t)g[3]!=port))return false;
 uint64_t value=g[0];
 if(!pci_pt_access(port,width,true,!(q&8),&value))return false;
 if(!pic_write(0,0x681e,rip+len))return false;
 if(q&8){uint64_t mask=width==4?UINT32_MAX:(UINT64_C(1)<<(width*8))-1;
  g[0]=width==4?value:(g[0]&~mask)|(value&mask);}
 return true;
}
