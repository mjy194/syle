#include "arch/x86/vmx/io_instruction.h"
/* Separate writable KVM profile. The original boot payload supplies capacity
 * admission only; every sector comes from the independently attached backing
 * file through the guarded PIO store. There is no RAM-image fallback. */
#include "../hvpp/vm/devices/virtio_blk/rw_transport.h"
#include "../hvpp/vm/devices/virtio_blk/firmware_ram_adapter.h"
#include "../include/syle/host_log.h"
#ifdef SYLE_M2_WINDOWS
static bool firmware_irq_line(struct firmware_vm*,unsigned,bool);
static bool win_irq_active(void);
#endif
static bool persistent_irq(struct firmware_vm*,bool);
#ifdef SYLE_BOOT_PERF
static bool persistent_drain(struct firmware_vm*);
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
static bool persistent_init(struct firmware_vm *vm,struct vro_io io,const uint8_t*seed,size_t n,bool retain_backing){
 if(!seed||n!=64u*1024u*1024u||vm->devices.backing.pending||vm->devices.backing.servicing)return false;
 if(!retain_backing){
#ifdef SYLE_BOOT_PERF
  if(boot_store.store.sectors){
   if(!host_block_take(&vm->devices.backing,&boot_store))return false;
  }else
#endif
  if(!host_block_bind(&vm->devices.backing))return false;
 }
 if(!vrwt_init(vm->devices.disk,io,vm->devices.backing.store))return false;
#ifdef SYLE_BOOT_PERF
 vm->devices.disk->deferred=vm->devices.backing.service!=0;
#endif
 return true;
}
static bool persistent_store_close(struct firmware_vm *vm){
 return host_block_close(&vm->devices.backing);
}
#include "firmware_disk_observe.inc"
static bool persistent_irq(struct firmware_vm *vm,bool level){
#ifdef SYLE_M2_WINDOWS
 if(!firmware_irq_line(vm,5,level))return false;
#endif
 return vm->devices.state->legacy_ready&&pm04_level5(&vm->devices.state->legacy.master,vm->devices.state->legacy.master.domain,level);
}
#ifdef SYLE_BOOT_PERF
static void persistent_job(void*);
static bool persistent_busy(const struct firmware_vm *vm){
 if(!vm->devices.state)return vm->devices.backing.pending||vm->devices.backing.servicing;
 return firmware_block_work_busy(&vm->devices.state->block_work,vm->devices.disk);
}
static bool persistent_service(struct firmware_vm *vm){
 if(!vm->devices.state||!vm->devices.disk)return false;
 return firmware_block_work_service(&vm->devices.state->block_work,vm->devices.disk,
                                    &vm->devices.backing,persistent_job,vm);
}
/* Destructive queue/lifecycle transitions own the stopped guest until its
 * last request has published used.idx. Never reuse its PFN or release RAM early. */
static bool persistent_drain(struct firmware_vm *vm){
 while(persistent_busy(vm))
  if(!persistent_service(vm))return false;
 return true;
}
#endif
struct persistent_platform_access {
 struct firmware_vm *vm;
 uint64_t next_rip;
 struct vmx_retirement retirement;
};
#ifdef SYLE_BOOT_PERF
static bool persistent_platform_drain(void *context){
 struct persistent_platform_access *access=context;return persistent_drain(access->vm);
}
#endif
static bool persistent_platform_flush(void *context){
 struct persistent_platform_access *access=context;
 struct host_block_binding *backing=&access->vm->devices.backing;
 return backing->store.flush(backing->store.ctx);
}
static bool persistent_platform_retire(void *context){
 struct persistent_platform_access *access=context;
 struct firmware_platform_control *state=&access->vm->platform_control;
 return vmx_retire(access->retirement.flags,access->retirement.blocking,
                   access->next_rip,&state->failed,&state->busy,0,irq_write);
}
static bool persistent_platform_read(void *context,uint32_t field,uint64_t *value){
 (void)context;return rd(field,value);
}
static bool persistent_platform_io(struct firmware_vm *vm,uint64_t *rax,
                                 uint16_t port,bool input,uint64_t next_rip){
 struct persistent_platform_access access={.vm=vm,.next_rip=next_rip};
 /* This platform path does not implement guest single-step/breakpoint
  * delivery. Prove the restricted event/debug state before draining or flush. */
 if(!vmx_capture_quiet_retirement(&access.retirement,0,persistent_platform_read))return false;
 struct platform_control_ops ops={
  .context=&access,.flush=persistent_platform_flush,.retire=persistent_platform_retire,
#ifdef SYLE_BOOT_PERF
  .drain=persistent_platform_drain,
#endif
 };
 return platform_control_io(&vm->platform_control,port,input,rax,&ops);
}
static bool persistent_cpu_reset(struct firmware_vm *vm,uint64_t *regs,uint64_t rip,uint64_t q,unsigned len){
 if(!platform_control_available(&vm->platform_control)||!len||len>15||rip>UINT64_MAX-len)return false;
 uint8_t b[15];size_t n=io_instruction_fetch(rip,b);unsigned port=q>>16;
 uint64_t cs;
 if(!rd(0x0802,&cs)||(cs&3)||!vmx_scalar_io_encoding(q,len,b,n)||(q&7)||
    (!(q&64)&&(uint16_t)regs[3]!=port))return false;
 if(port!=0x64&&port!=0xcf9)return false;
 return persistent_platform_io(vm,&regs[0],port,(q&8)!=0,rip+len);
}
static bool persistent_reset(uint64_t rip,uint64_t q,unsigned len){
 return persistent_cpu_reset(&firmware_vm,firmware_vm.bsp.native.gpr,rip,q,len);
}
static bool persistent_cpu_config_probe(struct firmware_vm *vm,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 if(!platform_control_available(&vm->platform_control)||!len||len>15||rip>UINT64_MAX-len)return false;
 uint8_t b[15];size_t n=io_instruction_fetch(rip,b);
 uint64_t cs;
 if(!rd(0x0802,&cs)||(cs&3)||!vmx_scalar_io_encoding(q,len,b,n)||(q&7)||
    (q>>16)!=0xcfb||(!(q&64)&&(uint16_t)g[3]!=0xcfb))return false;
 return persistent_platform_io(vm,&g[0],0xcfb,(q&8)!=0,rip+len);
}
static bool persistent_config_probe(uint64_t rip,uint64_t q,unsigned len){
 return irq_identity()&&persistent_cpu_config_probe(&firmware_vm,firmware_vm.bsp.native.gpr,rip,q,len);
}
