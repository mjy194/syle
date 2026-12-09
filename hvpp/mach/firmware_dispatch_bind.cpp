#include "../vm/firmware_dispatch.h"
#include "../vm/vm_cpu_legacy.h"
#if !defined(SYLE_TEST_VM_MOCK_CTX)
#include "../vm/vm.hpp"
#else
extern "C" bool syle_vm_ctx_bind_exits(struct syle_vm_handle, const struct vm_exit_handlers *);
#endif

#ifdef SYLE_UEFI_BSP_PROVIDER
extern "C" {
#include "../../hv/core/firmware_vm.h"
#include "umach_runtime.h"

bool syle_bsp_native_exit_admit(uint64_t, firmware_exit_frame *, bool *);
bool syle_bsp_native_timer_exit(const firmware_exit_frame *);
bool syle_bsp_native_instructions(struct firmware_vm *, const firmware_exit_frame *);
bool syle_bsp_native_io_exit(const firmware_exit_frame *);
bool syle_bsp_native_mmio_exit(const firmware_exit_frame *);
bool syle_bsp_native_cr_exit(const firmware_exit_frame *);
bool syle_bsp_native_rdmsr_exit(const firmware_exit_frame *);
bool syle_bsp_native_wrmsr_exit(const firmware_exit_frame *);
bool syle_bsp_native_wbinvd_exit(const firmware_exit_frame *);
vm_exit_action syle_bsp_native_async(void *, const vm_exit_info *, uint32_t);
vm_exit_action syle_ap_native_dispatch(void *, const vm_exit_info *);
}

namespace {
    bool syle_bsp_native_bsp_route(const firmware_exit_frame *frame) {
        return syle_bsp_native_instructions(&firmware_vm, frame);
    }

    vm_exit_action registered(void *ctx, const vm_exit_info *info, uint32_t expected, syle_bsp_exit_fn handler) {
        if (ctx != &firmware_vm || !info || info->reason != expected)
            return VM_EXIT_FAULT;
        if (info->cpu_id)
            return syle_ap_native_dispatch(ctx, info);
        firmware_exit_frame frame;
        bool handled;
        if (!syle_bsp_native_exit_admit(expected, &frame, &handled))
            return VM_EXIT_FAULT;
        return handled || handler(&frame) ? VM_EXIT_CONTINUE : VM_EXIT_FAULT;
    }

#define SYLE_FIRMWARE_ROUTE(slot, name, reason, bsp, ap) \
    vm_exit_action deliver_##name(void *ctx, const vm_exit_info *info) { \
        return registered(ctx, info, reason, syle_bsp_native_##bsp); \
    }
#include "../vm/firmware_routes.def"
#undef SYLE_FIRMWARE_ROUTE

    vm_exit_action deliver_vmx(void *ctx, const vm_exit_info *info) {
        if (!info || !((info->reason >= 19 && info->reason <= 27) || info->reason == 50 || info->reason == 53))
            return VM_EXIT_FAULT;
        return registered(ctx, info, info->reason, syle_bsp_native_bsp_route);
    }

    template <uint32_t reason>
    vm_exit_action deliver_async(void *ctx, const vm_exit_info *info) {
        return syle_bsp_native_async(ctx, info, reason);
    }
}

extern "C" bool syle_firmware_bind_dispatch(struct firmware_vm *vm) {
    if (!vm || !vm->vm_handle.owner)
        return false;
    vm_exit_handlers handlers{};
    handlers.ctx = vm;
#define SYLE_FIRMWARE_ROUTE(slot, name, reason, bsp, ap) handlers.on_##slot = deliver_##name;
#include "../vm/firmware_routes.def"
#undef SYLE_FIRMWARE_ROUTE
    handlers.on_vmx_instruction = deliver_vmx;
    handlers.on_irq_window = deliver_async<7>;
    handlers.on_external_irq = deliver_async<1>;
    handlers.on_tpr_threshold = deliver_async<43>;
    handlers.on_monitor_trap = deliver_async<37>;
#if !defined(SYLE_TEST_VM_MOCK_CTX)
    const bool ok = vm->vm_handle.owner &&
                    static_cast<syle::vm *>(vm->vm_handle.owner)->bind_exits_checked(vm->vm_handle.generation, handlers);
#else
    const bool ok = syle_vm_ctx_bind_exits(vm->vm_handle, &handlers);
#endif
    if (ok)
        syle_firmware_set_bsp_owner(vm);
    return ok;
}
#endif
