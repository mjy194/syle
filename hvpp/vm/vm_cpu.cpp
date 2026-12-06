#include "vm.hpp"
#include "vm_cpu_legacy.h"

namespace syle {

    vm_exit_action vm::dispatch_cpu_exit(uint64_t generation, const vm_exit_info &info) noexcept {
        detail::runtime_reference reference(_runtime, generation);
        auto *target = reference ? cpu(info.cpu_id) : nullptr;
        return target ? target->dispatch(info, _bus) : VM_EXIT_FAULT;
    }

    bool vm::send_ipi(uint32_t src, const ipi_req &req) noexcept {
        detail::runtime_reference reference(_runtime);
        if (!reference || !cpu(src) || _step_tx.is_failed())
            return false;
        if (!req.broadcast) {
            auto *target = cpu(req.dst);
            return target && target->receive_ipi(req.mode, req.vec);
        }
        // This API broadcasts to the other attached CPUs. The caller owns the
        // coordinator lane; model delivery is not concurrent with target entry.
        // INIT/SIPI can need a hardware binding per AP, so require a single AP.
        if (req.mode != 0 && req.mode != 4)
            return false;
        bool any = false;
        for (uint32_t id = 0; id < SYLE_GUEST_MAX_VCPUS; ++id) {
            auto *target = id == src ? nullptr : cpu(id);
            if (!target)
                continue;
            if (!target->can_ipi(req.mode, req.vec))
                return false;
            any = true;
        }
        for (uint32_t id = 0; id < SYLE_GUEST_MAX_VCPUS; ++id)
            if (auto *target = id == src ? nullptr : cpu(id); target && !target->receive_ipi(req.mode, req.vec))
                return false;
        return any;
    }

}  // namespace syle

extern "C" vm_exit_action syle_vm_ctx_dispatch_cpu_exit(syle_vm_handle handle, const vm_exit_info *info) {
    return handle.owner && info
               ? static_cast<syle::vm *>(handle.owner)->dispatch_cpu_exit(handle.generation, *info)
               : VM_EXIT_FAULT;
}

extern "C" bool syle_vcpu_bind_lapic(lvs_state *bank, guest_apic *apic) {
    return bank && bank->execution && apic && static_cast<syle::vcpu *>(bank->execution)->bind_interrupt_controller(apic);
}

extern "C" bool syle_vm_ctx_send_ipi(syle_vm_handle handle, uint32_t src, uint32_t dst, uint8_t vec, uint8_t mode) {
    if (!handle.owner)
        return false;
    auto &m = *static_cast<syle::vm *>(handle.owner);
    if (!m.acquire_runtime(handle.generation))
        return false;
    const bool ok = m.send_ipi(src, {dst, vec, mode, false});
    m.release_runtime();
    return ok;
}
