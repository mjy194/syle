#include "../../hv/uefi_control_abi.h"
#include "firmware_start.h"
#include "mach_mem_api.h"
#include "../vm/runtime_abi.h"
#include "../vm/persistent_runtime.h"
#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
#include "firmware_mem_binding.hpp"
#include "../vmm.hpp"
#else
extern "C" {
bool fwm_cpp_synchronize(struct firmware_memory *);
bool fwm_cpp_can_enter(const struct firmware_memory *);
bool syle_vm_unbind_devices(void);
}
#endif
extern "C" {
#include "../../hv/core/firmware_vm_backing.h"
#include "../../include/syle/guest_control.h"
void syle_round_failure(struct firmware_vm *, unsigned);
}
static bool mem_sync_and_ready(const firmware_vm *vm) noexcept {
#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
 auto *binding = vm ? static_cast<syle::mach::firmware_mem_binding *>(vm->memory_binding) : nullptr;
 return binding && binding->synchronize() && binding->can_enter();
#else
 return vm && fwm_cpp_synchronize(vm->memory) && fwm_cpp_can_enter(vm->memory);
#endif
}
static int fail_step(firmware_vm *vm, unsigned line) {
 syle_round_failure(vm, line);
 return 1;
}
static unsigned halted_aps(const firmware_vm *vm, unsigned count) {
 unsigned halted = 0;
 for (unsigned i = 0; i + 1 < count; ++i) {
  const auto &ap = vm->aps[i];
  if (ap.starts && ap.last_reason == 12 && !ap.initialized && !ap.runnable && !ap.halt_if)
   ++halted;
 }
 return halted;
}
static void resume_log(const firmware_vm *vm,uint64_t hash,const syle_firmware_start_io *o){
 o->log("FMG.RESUME same_guest=1 generation=");o->hex(vm->control.generation);
 o->log(" entries_unchanged=");o->hex(vm->control.entries_at_stop);
 o->log(" state_hash=");o->hex(hash);o->log("\n");
}
int syle_firmware_start(struct firmware_vm *vm,struct syle_firmware_start_state *s,
                        const struct syle_firmware_start_io *o,bool *restart){
 *restart=false;
 if(!o->safe()||!mem_sync_and_ready(vm))return 1;
 const bool resuming=vm->control.paused;
 uint64_t resume_hash=0;
 if(!syle_uefi_control_resume(syle_uefi_control_provider(),&resume_hash))return 1;
 int result;
 bool power_on=false;
 if(o->power_menu){
  if(o->boot_perf&&s->generation!=vm->control.generation){
   s->closing_s5=false;s->logging_poweroff=false;s->resume_pending_s5=false;s->generation=vm->control.generation;
  }
  power_on=vm->devices->state->pci.pm.poweroff&&(!o->boot_perf||!s->closing_s5);
  result=vm->devices->state->pci.pm.poweroff?0:syle_uefi_control_run(syle_uefi_control_provider(),resuming);
  if(!result&&!power_on&&vm->devices->state->pci.pm.poweroff){
   if(o->boot_perf&&vm->devices->backing.usb){
    if(!s->closing_s5){
     o->log("FMG.S5_RECEIVED generation=");o->hex(vm->control.generation);o->log("\n");
     s->closing_s5=true;
     vm->devices->state->block_work.checkpoint_pending=true;
     vm->devices->state->block_work.shutdown_barrier=true;
    }
    if(!o->block_job||!syle_persistent_service(vm,o->block_job)){s->resume_pending_s5=false;return fail_step(vm,__LINE__);}
    if(syle_persistent_busy(vm)){
     if(resuming){s->resume_pending_s5=true;s->resume_pending_hash=resume_hash;vm->control.paused=false;}
     vm->control.running=true;return result;
    }
   }else{
    o->log("FMG.S5_RECEIVED generation=");o->hex(vm->control.generation);o->log("\n");
    if(!vm->devices->backing.store.flush(vm->devices->backing.store.ctx))return fail_step(vm,__LINE__);
    o->log("FMG.S5_DISK_FLUSHED\n");
   }
   if(!o->boot_perf||!s->logging_poweroff){
    if(!o->quiesce_restart()){s->resume_pending_s5=false;return fail_step(vm,__LINE__);}
    o->display_revoke();
    o->output_mode(0);
    if(o->boot_perf)o->usb_commands();
    o->log("FMG.POWER_OFF generation=");o->hex(vm->control.generation);o->log("\n");
    if(o->boot_perf&&vm->devices->backing.usb){
     if(resuming){s->resume_pending_s5=true;s->resume_pending_hash=resume_hash;vm->control.paused=false;}
     vm->devices->state->block_work.checkpoint_pending=true;s->logging_poweroff=true;vm->control.running=true;return result;
    }
   }
   s->closing_s5=false;s->logging_poweroff=false;
   vm->control.running=false;
   *o->mouse_down=(vm->devices->state->ps2.buttons&1)!=0;
   if(o->ps2_in(0x64)!=0xff){
    if(!o->ps2_out(0x64,0x60)||!o->ps2_out(0x60,0x64)){
     s->resume_pending_s5=false;return fail_step(vm,__LINE__);
    }
    for(unsigned i=0;i<64&&(o->ps2_in(0x64)&1);i++)(void)o->ps2_in(0x60);
    if(!o->ps2_out(0x60,0xf4)){s->resume_pending_s5=false;return fail_step(vm,__LINE__);}
   }
   if(resuming||(o->boot_perf&&s->resume_pending_s5)){
    resume_log(vm,resuming?resume_hash:s->resume_pending_hash,o);
    s->resume_pending_s5=false;vm->control.paused=false;
   }
   return SYLE_GUEST_POWERED_OFF;
  }
  if(!result&&(vm->platform_control.reboot||power_on)){
   if(!o->quiesce_restart())return fail_step(vm,__LINE__);
   if(o->boot_perf)o->usb_commands();
   o->log(power_on?"FMG.POWER_ON previous_generation=":"FMG.RESTART requested generation=");o->hex(vm->control.generation);
   if(!power_on&&o->restart_host){o->log(" target=host\n");o->reboot_host();}
   o->log(" target=guest\n");
   *restart=true;return 0;
  }
 }else{
  result=syle_uefi_control_run(syle_uefi_control_provider(),resuming);
 }
 if(o->runtime_smp&&!result&&vm->bsp_halted&&!vm->reported_halt&&
    1+halted_aps(vm,o->vcpu_count)==o->vcpu_count){
  vm->reported_halt=true;
  o->log("FMG.L1_HALTED cpus=");o->hex(o->vcpu_count);o->log("\n");
 }
 if(o->display&&!result&&!o->display(vm->memory,&vm->devices->state->firmware_config.graphics,
                                      vm->bsp.firmware_apic.reference,false))result=fail_step(vm,__LINE__);
 if(o->poll&&!result)o->poll();
 if(!result&&resuming){resume_log(vm,resume_hash,o);vm->control.paused=false;}
 vm->control.running=result==0;
 return result;
}
bool syle_firmware_quiesce(struct firmware_vm *vm,void (*drop)(bool),
                          bool (*display)(struct firmware_memory *,const struct frfb_state *,uint64_t,bool)){
 if(!vm)return false;
 if(drop)drop(true);
 return !display||!vm->devices->state||
        display(vm->memory,&vm->devices->state->firmware_config.graphics,vm->bsp.firmware_apic.reference,true);
}
bool syle_firmware_flush(struct firmware_vm *vm){
 const auto &store=vm->devices->backing.store;
 return store.flush&&store.flush(store.ctx);
}
bool syle_firmware_unbind_devices(struct firmware_vm *vm){
 if(!vm)return false;
 if(vm->devices->state){
#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
  auto *vmm=static_cast<syle::vmm *>(vm->vmm_owner);
  if(!vmm||!vmm->unbind_devices())return false;
#else
  if(!syle_vm_unbind_devices())return false;
#endif
  firmware_vm_bind_devices(vm,nullptr);
 }
 return true;
}
