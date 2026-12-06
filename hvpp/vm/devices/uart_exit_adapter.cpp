#include "legacy_adapters.h"
#include "../legacy_disk_runtime.h"
extern "C" {
#include "../../../hv/core/firmware_vcpu.h"
#include "../../../hv/firmware_lint0_quiet.h"
#include "../../../hv/firmware_mmio_memory.h"
#include "state.h"
#include "pio_adapters.h"
}
/* REP OUTSB supports buffered COM1 writes. Commit one
 * byte per exit so each device effect has a matching RSI/RCX update and
 * interrupts remain deliverable between repetitions. */
struct uart_commit { const struct syle_uart_io *io; uint64_t rip; };
static bool disk_uart_outs_commit(void *context,uint32_t field,uint64_t value){
 (void)value;
 const auto &c = *static_cast<const uart_commit *>(context);
 return field==0x681e&&c.io->write(nullptr,field,c.rip);
}
bool syle_uart_outs(struct firmware_memory *memory, struct lpd_domain *isa, const struct syle_uart_io *io,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 uint8_t bytes[15],value;uint64_t ar,selector,flags,gpa;
 struct fmm_memory m{};
 m.memory=memory;
 if(q!=UINT64_C(0x3f80030)||len!=2||rip>UINT64_MAX-2||(uint16_t)g[3]!=0x3f8||
    io->fetch(io->ctx,rip,bytes)<2||bytes[0]!=0xf3||bytes[1]!=0x6e||
    !io->rd(0x6800,&m.cr0)||!io->rd(0x6802,&m.cr3)||!io->rd(0x6804,&m.cr4)||!io->rd(0x2806,&m.efer)||
    !io->rd(0x6808,&m.cs_base)||!io->rd(0x4816,&ar)||!io->rd(0x0802,&selector)||!io->rd(0x6820,&flags)||
    (selector&3)||(ar&0x6000)!=0x2000)return false;
 m.cs_ar=(uint32_t)ar;m.cs_selector=(uint16_t)selector;
 if(!g[2])return io->write(0,0x681e,rip+2);
 uint64_t next_si=g[4]+((flags&0x400)?UINT64_MAX:1);
 if(((flags&0x400)?g[4]==0:g[4]==UINT64_MAX)||
    !fmm_translate(&m,g[4],FMM_READ,&gpa)||!fwm_read_ram(memory,gpa,&value,1))return false;
 uint64_t regs[15];
 uart_commit commit{io, g[2]==1?rip+2:rip};
 for(unsigned i=0;i<15;i++)regs[i]=g[i];
 regs[0]=value;
 if(!lpd_uart_io(isa,regs,rip,UINT64_C(0x3f80000),1,&commit,disk_uart_outs_commit))return false;
 g[4]=next_si;g[2]--;
 bool available;uint8_t byte;
 if(!lpd_recv(isa,&available,&byte))return false;
 if(available)io->output(byte);
 return true;
}
bool syle_uart_io(struct firmware_memory *memory, struct lpd_domain *isa, const struct syle_uart_io *io,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
  if(q&16)return syle_uart_outs(memory,isa,io,g,rip,q,len);
  if(!lpd_uart_io(isa,g,rip,q,len,0,io->write))return false;
  bool available;uint8_t byte;
  if(!lpd_recv(isa,&available,&byte))return false;
  if(available)io->output(byte);
  return true;
}
