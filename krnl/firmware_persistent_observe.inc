/* Separate writable KVM profile. The original boot payload supplies capacity
 * admission only; every sector comes from the independently attached backing
 * file through the guarded PIO store. There is no RAM-image fallback. */
#include "virtio_blk/rw_transport.h"
#include "virtio_blk/firmware_ram_adapter.h"
#include "virtio_blk/ata_pio.h"
#include "virtio_blk/xhci_bot.h"
static struct vrw_store persistent_store;
static bool persistent_uses_xhci;
#ifdef SYLE_M2_WINDOWS
static bool win_irq_line(unsigned,bool);
static bool win_irq_active(void);
#endif
static bool persistent_irq(bool);
#ifdef SYLE_BOOT_PERF
static bool persistent_drain(void);
#endif
static bool persistent_bind(struct vrw_store *store){
 persistent_uses_xhci=false;
 if(!syle_ata_bind(store)){
  if(!syle_xhci_bind(store))return false;
  persistent_uses_xhci=true;
 }
 return true;
}
#ifdef SYLE_BOOT_PERF
/* Transfer the early binding once. The driver and DMA allocations stay
 * live across the switch to the management page tables. */
static struct vrw_store boot_store;
void firmware_early_storage(void){
 log_text("EARLY.PAGING_READY storage_probe_begin\n");
 if(!persistent_bind(&boot_store))log_text("EARLY.STORAGE_PROBE_FAILED\n");
}
#endif
static bool persistent_init(struct vrwt*s,struct vro_io io,const uint8_t*seed,size_t n){
 if(!seed||n!=64u*1024u*1024u)return false;
#if defined(SYLE_M2_HOST_PARALLEL) && defined(SYLE_M2_WINDOWS)
 if(!win_warm_restart){
#endif
#ifdef SYLE_BOOT_PERF
 if(boot_store.sectors){
  persistent_store=boot_store;
  boot_store=(struct vrw_store){0};
 }else
#endif
 if(!persistent_bind(&persistent_store))return false;
#if defined(SYLE_M2_HOST_PARALLEL) && defined(SYLE_M2_WINDOWS)
 }
#endif
 if(!vrwt_init(s,io,persistent_store))return false;
#ifdef SYLE_BOOT_PERF
 s->deferred=persistent_uses_xhci;
#endif
 return true;
}
static bool persistent_store_close(void){
 return persistent_uses_xhci?syle_xhci_close():syle_ata_close();
}
#define vrt vrwt
#define vrt_init persistent_init
#define vrt_config vrwt_config
#define vrt_io vrwt_io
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
static void persistent_job(void);
static bool persistent_busy(void){
 return usb_job_active||usb_checkpoint_pending||usb_shutdown_barrier||
        (disk_state.deferred&&disk_state.pending);
}
static bool persistent_service(void){
 if(disk_state.deferred&&persistent_busy()){
  usb_job_active=!syle_xhci_service(usb_job_active?0:persistent_job);
 }
 return !disk_state.failed;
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
 if(!rd(0x0802,&cs)||(cs&3)||!fpp_encoding(q,len,b,n)||(q&7)||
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
   if(!persistent_store.flush(persistent_store.ctx))return false;
   persistent_reboot=true;
  }
 }
 return irq_write(0,0x681e,rip+len);
}
static bool persistent_reset(uint64_t rip,uint64_t q,unsigned len){
 return persistent_cpu_reset(native.gpr,rip,q,len);
}
/* Type-1-only platform: CFB is the legacy mechanism-selection probe latch;
 * it does not alter the distinct CF8 address DWORD or expose conf2 cycles. */
static uint8_t persistent_cfb;
static bool persistent_cpu_config_probe(uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 uint8_t b[15];size_t n=io_instruction_fetch(rip,b);
 if(!fpp_encoding(q,len,b,n)||(q&7)||(q>>16)!=0xcfb)return false;
 if(!(q&8)&&(uint8_t)g[0]>1)return false;
 if(!irq_write(0,0x681e,rip+len))return false;
 if(q&8)g[0]=(g[0]&~UINT64_C(255))|persistent_cfb;
 else persistent_cfb=(uint8_t)g[0];
 return true;
}
static bool persistent_config_probe(uint64_t rip,uint64_t q,unsigned len){
 return irq_identity()&&persistent_cpu_config_probe(native.gpr,rip,q,len);
}
