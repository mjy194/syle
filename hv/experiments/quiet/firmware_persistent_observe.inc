#include "../../arch/x86/vmx/io_instruction.h"
/* Separate writable KVM profile. The original boot payload supplies capacity
 * admission only; every sector comes from the independently attached backing
 * file through the guarded PIO store. There is no RAM-image fallback. */
#include "../../../hvpp/vm/devices/virtio_blk/rw_transport.h"
#include "../../../hvpp/vm/devices/virtio_blk/ram_adapter.h"
#include "../../../include/syle/host_log.h"
#ifdef SYLE_M2_WINDOWS
static bool win_irq_line(unsigned,bool);
static bool win_irq_active(void);
#endif
static bool persistent_irq(bool);
#ifdef SYLE_BOOT_PERF
static bool persistent_drain(void);
#endif
#ifdef SYLE_BOOT_PERF
/* Transfer the early binding once. The driver and DMA allocations stay
 * live across the switch to the management page tables. */
static struct host_block_binding boot_store;
void firmware_early_storage(void){
 log_text("EARLY.PAGING_READY storage_probe_begin\n");
 if(!host_block_bind(&boot_store))log_text("EARLY.STORAGE_PROBE_FAILED\n");
}
#endif
static bool persistent_init(struct vrwt*s,struct vro_io io,const uint8_t*seed,size_t n){
 if(!seed||n!=64u*1024u*1024u)return false;
#if defined(SYLE_M2_HOST_PARALLEL) && defined(SYLE_M2_WINDOWS)
 if(!win_warm_restart){
#endif
#ifdef SYLE_BOOT_PERF
 if(boot_store.store.sectors){
  firmware_vm.devices->backing=boot_store;
  boot_store=(struct host_block_binding){0};
 }else
#endif
 if(!host_block_bind(&firmware_vm.devices->backing))return false;
#if defined(SYLE_M2_HOST_PARALLEL) && defined(SYLE_M2_WINDOWS)
 }
#endif
 if(!vrwt_init(s,io,firmware_vm.devices->backing.store))return false;
#ifdef SYLE_BOOT_PERF
 s->deferred=firmware_vm.devices->backing.service!=0;
#endif
 return true;
}
static bool persistent_store_close(void){
 return host_block_close(&firmware_vm.devices->backing);
}
#include "firmware_disk_observe.inc"
static bool persistent_irq(bool level){
#ifdef SYLE_M2_WINDOWS
 if(!win_irq_line(5,level))return false;
#endif
 return disk_legacy_ready&&pm04_level5(&disk_legacy.master,disk_legacy.master.domain,level);
}
#ifdef SYLE_BOOT_PERF
static bool usb_checkpoint_pending,usb_job_active,usb_shutdown_barrier;
static bool usb_checkpoint_failed;
static void persistent_job(void*);
static bool persistent_busy(void){
 return usb_job_active||usb_checkpoint_pending||usb_shutdown_barrier||
        (firmware_vm.devices->disk->deferred&&firmware_vm.devices->disk->pending);
}
static bool persistent_service(void){
 if(firmware_vm.devices->disk->deferred&&persistent_busy()){
  enum host_block_progress progress=host_block_service(&firmware_vm.devices->backing,usb_job_active?0:persistent_job,usb_job_active?0:&firmware_vm);
  if(progress==HOST_BLOCK_REJECTED)return false;
  usb_job_active=progress==HOST_BLOCK_PENDING;
 }
 return !firmware_vm.devices->disk->failed;
}
/* Destructive queue/lifecycle transitions own the stopped guest until its
 * last request has published used.idx. Never reuse its PFN or release RAM early. */
static bool persistent_drain(void){
 while(persistent_busy())
  if(!persistent_service())return false;
 return true;
}
#endif
static bool persistent_reboot;
static uint8_t persistent_cf9;
static bool persistent_cpu_reset(uint64_t *regs,uint64_t rip,uint64_t q,unsigned len){
 uint8_t b[15];size_t n=io_instruction_fetch(rip,b);unsigned port=q>>16;
 uint64_t cs;
 if(!rd(0x0802,&cs)||(cs&3)||!vmx_scalar_io_encoding(q,len,b,n)||(q&7)||
    (!(q&64)&&(uint16_t)regs[3]!=port))return false;
 if(port!=0x64&&port!=0xcf9)return false;
 if(q&8){
  regs[0]=(regs[0]&~UINT64_C(255))|(port==0xcf9?persistent_cf9:0);
 }else{
  uint8_t value=regs[0];
  if(port==0xcf9)persistent_cf9=value&0x0e;
  if(port==0x64&&value!=0xfe)return false;
  if(port==0x64||(value&4)){
#ifdef SYLE_BOOT_PERF
   if(!persistent_drain())return false;
#endif
   if(!firmware_vm.devices->backing.store.flush(firmware_vm.devices->backing.store.ctx))return false;
   persistent_reboot=true;
  }
 }
 return irq_write(0,0x681e,rip+len);
}
static bool persistent_reset(uint64_t rip,uint64_t q,unsigned len){
 return persistent_cpu_reset(firmware_vm.bsp.native.gpr,rip,q,len);
}
/* Type-1-only platform: CFB is the legacy mechanism-selection probe latch;
 * it does not alter the distinct CF8 address DWORD or expose conf2 cycles. */
static uint8_t persistent_cfb;
static bool persistent_cpu_config_probe(uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 uint8_t b[15];size_t n=io_instruction_fetch(rip,b);
 if(!vmx_scalar_io_encoding(q,len,b,n)||(q&7)||(q>>16)!=0xcfb)return false;
 if(!(q&8)&&(uint8_t)g[0]>1)return false;
 if(!irq_write(0,0x681e,rip+len))return false;
 if(q&8)g[0]=(g[0]&~UINT64_C(255))|persistent_cfb;
 else persistent_cfb=(uint8_t)g[0];
 return true;
}
static bool persistent_config_probe(uint64_t rip,uint64_t q,unsigned len){
 return irq_identity()&&persistent_cpu_config_probe(firmware_vm.bsp.native.gpr,rip,q,len);
}
