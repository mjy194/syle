#include "disk_exit_adapter.h"
#include "../legacy_disk_runtime.h"
extern "C" {
#include "../../../hv/core/firmware_vm_backing.h"
#include "virtio_blk/rw_transport.h"
#include "../../../hv/arch/x86/vmx/io_instruction.h"
}
template<class T>
static bool matches_port(const T *disk,uint16_t port) {
 return syle_ldr_disk_port(disk->bar,disk->probe,disk->command,port);
}
bool syle_disk_port(const struct firmware_vm *vm,uint16_t port,bool writable){
 const void *disk=vm->devices->disk;
 return vm->devices->state->disk_attached&&disk&&
  (writable?matches_port(static_cast<const vrwt *>(disk),port):matches_port(static_cast<const vrt *>(disk),port));
}
template<class T>
static bool disk_cpu_io(struct firmware_vm *vm,T *disk,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len,bool config,const struct syle_disk_exit_ops *ops){
 struct firmware_block_access *guard=&vm->devices->state->disk_access;
 if(guard->busy){guard->failed=true;return false;}
 if(guard->failed||disk->failed||!len||len>15||rip>UINT64_MAX-len)return false;
 uint8_t b[15];unsigned available=(unsigned)ops->fetch(vm,rip,b);
 unsigned size=q&7,width=size==3?4:size==1?2:1,port=(q>>16)&65535;
 bool input=(q&8)!=0;
 if(disk->failed||!ops->observe()||!vmx_scalar_io_encoding(q,len,b,available)||
    (!(q&64)&&(uint16_t)g[3]!=port))return false;
 uint32_t value=(uint32_t)g[0];
 if(width<4)value&=(1u<<(width*8))-1;
 if(config){
  unsigned off=(vm->devices->state->pci.pci.address&252)+(port-0xcfc);
  if(!input&&off==16&&width==4&&!syle_ldr_disk_bar_valid(value,vm->devices->state->console.bar))return false;
 }
 /* No guest debug-trap delivery is implemented by this I/O adapter. Capture
  * the restricted event/debug state before any queue or backing-store effect. */
 struct vmx_retirement retirement;
 if(!vmx_capture_quiet_retirement(&retirement,0,ops->read))return false;
 guard->busy=true;
 T next{};bool ok;
 if constexpr (__is_same(T,vrwt)) {
 if(ops->perf&&disk->deferred&&!input){
  bool queue_reset=!config&&!value&&(port==disk->bar+8u||port==disk->bar+18u);
  bool stop_dma=config&&((vm->devices->state->pci.pci.address&252)+(port-0xcfc)==4)&&!(value&4);
  if((queue_reset||stop_dma)&&(!ops->drain(vm)||guard->failed||!guard->busy||disk->failed))goto failed;
 }
 }
 next=*disk;
 if(config){
  unsigned off=(vm->devices->state->pci.pci.address&252)+(port-0xcfc);
  ok=ops->config(&next,off,width,!input,&value);
 }else{
  unsigned off=port-next.bar;
  if(!input&&off==8&&value){
   uint8_t a[2],u[2];uint64_t base=(uint64_t)value<<12;
   if(!next.io.read(next.io.ctx,base+2050,a,2)||guard->failed||!guard->busy||disk->failed||
      !next.io.read(next.io.ctx,base+4098,u,2)||guard->failed||!guard->busy||disk->failed||
      a[0]||a[1]||u[0]||u[1])goto failed;
  }
  bool notify=false;
  if constexpr (__is_same(T,vrwt)) notify=ops->perf&&!next.deferred&&!input&&off==16;
  uint64_t start=notify?ops->clock():0;
  ok=ops->pio(&next,(uint16_t)port,width,!input,&value);
  if(notify){
   uint64_t ticks=ops->clock()-start;
   vm->devices->state->block_work.ticks+=ticks;
   if(ticks>vm->devices->state->block_work.max_ticks)vm->devices->state->block_work.max_ticks=ticks;
  }
 }
 if(!ok||guard->failed||!guard->busy||disk->failed||
    !vmx_retire(retirement.flags,retirement.blocking,rip+len,&guard->failed,&guard->busy,0,ops->write)||guard->failed||!guard->busy||disk->failed){disk->failed=true;
  if constexpr (__is_same(T,vrwt)) disk->backend.failure_line=next.backend.failure_line;
  disk->backend.failed=true;vfr_abort(&vm->devices->disk_ram);goto failed;}
 *disk=next;
 if constexpr (__is_same(T,vrwt)) {
 if(!ops->irq(vm,vrwt_irq(disk))||guard->failed||!guard->busy||disk->failed){disk->failed=true;goto failed;}
 }
 if(input){uint64_t mask=width==4?UINT32_MAX:(UINT64_C(1)<<(width*8))-1;g[0]=width==4?value:(g[0]&~mask)|value;}
 guard->busy=false;return true;
failed:
 /* Drain may still own a suspended task. Retain its resources; the lifecycle
  * owner must finish cleanup before resetting this guard or reclaiming RAM. */
 guard->failed=true;guard->busy=false;return false;
}


bool syle_disk_cpu_io(struct firmware_vm *vm,uint64_t *g,uint64_t rip,uint64_t q,unsigned len,bool config,const struct syle_disk_exit_ops *ops){
 void *disk=vm->devices->disk;
 if(ops->writable)return disk_cpu_io(vm,static_cast<vrwt *>(disk),g,rip,q,len,config,ops);
 return disk_cpu_io(vm,static_cast<vrt *>(disk),g,rip,q,len,config,ops);
}
