#include "managed_telemetry.h"
#include "../../hv/uefi_control_abi.h"
#include "firmware_memory_owner.h"
#include "../vm/persistent_runtime.h"
#include "mach_mem_api.h"
#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
#include "firmware_mem_binding.hpp"
#include "../vmm.hpp"
#else
extern "C" {
void *fwm_cpp_bind(struct firmware_memory *, const struct fwm_cpp_lifecycle_ops *);
bool fwm_cpp_can_reset(const struct firmware_memory *, bool retained);
bool fwm_cpp_query(const struct firmware_memory *, struct fwm_cpp_info *);
bool fwm_cpp_retain(struct firmware_memory *);
bool fwm_cpp_release(struct firmware_memory *);
bool syle_vm_bind_clock(void *ctx, bool (*sample_ns)(void *, uint64_t *));
struct syle_vm_handle syle_vm_active_handle(void);
}
#endif
extern "C" {
#include "../../hv/core/firmware_vm_backing.h"
#include "../../include/syle/host_memory.h"
#include "../../hv/linux_host_clock_runtime.h"
#include "../../include/syle/guest_control.h"
bool syle_firmware_bind_dispatch(struct firmware_vm *);
}

namespace {
#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
    alignas(syle::mach::firmware_mem_slot) unsigned char g_firmware_mem_slot_storage[sizeof(syle::mach::firmware_mem_slot)]{};
    syle::mach::firmware_mem_slot *g_firmware_mem_slot{};

    syle::mach::firmware_mem_slot &firmware_mem_storage() noexcept {
        if (!g_firmware_mem_slot)
            g_firmware_mem_slot =
                ::new (static_cast<void *>(g_firmware_mem_slot_storage)) syle::mach::firmware_mem_slot();
        return *g_firmware_mem_slot;
    }
    syle::mach::firmware_mem_binding *mem_binding(const firmware_vm *vm) noexcept {
        return vm ? static_cast<syle::mach::firmware_mem_binding *>(vm->memory_binding) : nullptr;
    }
    bool mem_bind(firmware_vm *vm, const fwm_cpp_lifecycle_ops *ops) noexcept {
        if (!vm)
            return false;
        auto *vmm = static_cast<syle::vmm *>(vm->vmm_owner);
        if (!vmm || !firmware_mem_storage().bind(*vmm, vm->memory, ops))
            return false;
        vm->memory_binding = syle::mach::find_firmware_memory(*vmm, vm->memory);
        return vm->memory_binding != nullptr;
    }
    bool mem_can_reset(const firmware_vm *vm, bool retained) noexcept {
        auto *binding = mem_binding(vm);
        return binding && binding->can_reset(retained);
    }
    bool mem_query(const firmware_vm *vm, fwm_cpp_info *out) noexcept {
        auto *binding = mem_binding(vm);
        if (!binding || !out)
            return false;
        *out = binding->query();
        return true;
    }
    bool mem_retain(firmware_vm *vm) noexcept {
        auto *binding = mem_binding(vm);
        return binding && binding->retain();
    }
    bool mem_release(firmware_vm *vm) noexcept {
        auto *binding = mem_binding(vm);
        return binding && binding->close();
    }
#else
    bool mem_bind(firmware_vm *vm, const fwm_cpp_lifecycle_ops *ops) noexcept {
        if (!vm)
            return false;
        void *bound = fwm_cpp_bind(vm->memory, ops);
        if (!bound)
            return false;
        vm->memory_binding = bound;
        return true;
    }
    bool mem_can_reset(const firmware_vm *vm, bool retained) noexcept {
        return vm && fwm_cpp_can_reset(vm->memory, retained);
    }
    bool mem_query(const firmware_vm *vm, fwm_cpp_info *out) noexcept {
        return vm && fwm_cpp_query(vm->memory, out);
    }
    bool mem_retain(firmware_vm *vm) noexcept {
        return vm && fwm_cpp_retain(vm->memory);
    }
    bool mem_release(firmware_vm *vm) noexcept {
        return vm && fwm_cpp_release(vm->memory);
    }
#endif
}  // namespace

bool syle_firmware_work_idle(const struct firmware_vm *vm){
 return !vm->devices->backing.pending&&!vm->devices->backing.servicing&&
        (!vm->devices->state||!vm->devices->state->block_work.active);
}
bool syle_firmware_reserve(struct firmware_vm *vm,uint64_t profile,bool *retain,uint64_t *baseline,
                            const struct syle_firmware_reserve_ops *o){
 if(!syle_firmware_work_idle(vm))return false;
 uint64_t requested=0;
 if(o->runtime_smp){
  requested=profile>>SYLE_GUEST_CREATE_VCPU_SHIFT;
  profile&=SYLE_GUEST_CREATE_PROFILE_MASK;
  if(!requested)requested=o->vcpu_default;
  if(requested>o->capacity||(o->nested&&profile==SYLE_GUEST_NESTED_BOOT_PROFILE&&requested>o->nested_capacity))return false;
 }
 if(profile!=SYLE_GUEST_BOOT_PROFILE&&(!o->nested||profile!=SYLE_GUEST_NESTED_BOOT_PROFILE))return false;
 if(o->nested)vm->nested_enabled=profile==SYLE_GUEST_NESTED_BOOT_PROFILE;
 if(o->runtime_smp){vm->vcpu_count=static_cast<unsigned>(requested);vm->bsp_halted=vm->reported_halt=false;}
 if(!*o->resources_ready||!mem_bind(vm,o->memory)||!mem_can_reset(vm,o->retain))return false;
 if(!o->create_devices(vm))return false;
 o->fresh(vm);
 if(o->display_reset)o->display_reset();
 *retain=o->retain;
 *baseline=o->retain?0:pmm_get_stats().allocated_pages;
 return true;
}
bool syle_firmware_clock_sample(void *ctx,uint64_t *out){
 return syle_managed_clock_sample_ns(static_cast<const struct lhcr_source *>(ctx),out);
}
bool syle_firmware_activate(struct firmware_vm *vm,const struct syle_firmware_activate_ops *o){
 if(!o->prepare(vm)){vm->control.failed=true;o->failed(vm);return false;}
#if !defined(SYLE_TEST_UMACH_MOCK_VMM)
 auto *vmm=static_cast<syle::vmm *>(vm->vmm_owner);
 if(!vmm)return false;
 if(o->clock->sample&&!vmm->bind_clock(o->clock,syle_firmware_clock_sample))return false;
 vm->vm_handle=vmm->active_handle();
#else
 if(o->clock->sample&&!syle_vm_bind_clock(o->clock,syle_firmware_clock_sample))return false;
 vm->vm_handle=syle_vm_active_handle();
#endif
 return syle_firmware_bind_dispatch(vm);
}
enum syle_firmware_release_phase syle_firmware_release_prepare(struct firmware_vm *vm,const struct syle_firmware_release_io *o){
 if(!vm->control.owned){
  struct fwm_cpp_info info;
  if(!mem_query(vm,&info)||mem_can_reset(vm,false))return SYLE_FIRMWARE_RELEASE_IDLE;
  // Retained memory can outlive a prepare that failed before reacquiring ownership.
  vm->control.owned=true;vm->control.failed=true;
  if(o->warm)*o->warm=false;
 }
 if(o->warm&&*o->warm){
  struct fwm_cpp_info info;
  if(!mem_query(vm,&info))return SYLE_FIRMWARE_RELEASE_BLOCKED;
  if(info.phase==fwm_cpp_failed||info.phase==fwm_cpp_closing||info.phase==fwm_cpp_quarantined)*o->warm=false;
 }
 if(o->block_job&&!syle_persistent_drain(vm,o->block_job))return SYLE_FIRMWARE_RELEASE_BLOCKED;
 if(!syle_firmware_work_idle(vm))return SYLE_FIRMWARE_RELEASE_BLOCKED;
 if(!o->warm||!*o->warm){
  if(o->shutdown_pt&&(o->pt_active()||o->dma_active())&&!o->shutdown_pt())return SYLE_FIRMWARE_RELEASE_BLOCKED;
  if(vm->devices->backing.store.sectors&&!host_block_close(&vm->devices->backing))return SYLE_FIRMWARE_RELEASE_BLOCKED;
 }
 return SYLE_FIRMWARE_RELEASE_READY;
}
enum syle_firmware_release_phase syle_firmware_release_finish(struct firmware_vm *vm,const struct syle_firmware_release_io *o){
 struct fwm_cpp_info info{};
 const bool queried=mem_query(vm,&info);
 if(o->warm&&*o->warm){
  if((!queried||info.phase!=fwm_cpp_retained)&&!mem_retain(vm))return SYLE_FIRMWARE_RELEASE_BLOCKED;
  vm->vm_handle={};
  if(!syle_uefi_control_reap(syle_uefi_control_provider()))return SYLE_FIRMWARE_RELEASE_BLOCKED;
  syle_uefi_control_retire(syle_uefi_control_provider());
  return SYLE_FIRMWARE_RELEASE_IDLE;
 }
 if((!queried||info.phase!=fwm_cpp_closed)&&!mem_release(vm))return SYLE_FIRMWARE_RELEASE_BLOCKED;
 if(pmm_get_stats().allocated_pages!=vm->control.baseline_pages){o->log("FMG.RELEASE page_balance_failed\n");return SYLE_FIRMWARE_RELEASE_BLOCKED;}
 // Early CREATE failure may not have installed the coordinator callback.
 if(!syle_uefi_control_reap(syle_uefi_control_provider()))return SYLE_FIRMWARE_RELEASE_BLOCKED;
 return SYLE_FIRMWARE_RELEASE_READY;
}
