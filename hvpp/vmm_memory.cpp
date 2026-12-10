#include "vmm.hpp"

namespace syle {

    bool vmm::can_bind_memory(bool fresh) const noexcept {
        if (_manager_closed || _transitioning || _vm._step_tx.is_busy() ||
            (_phase != HV_INSTANCE_ENABLED && _phase != HV_INSTANCE_DISABLED))
            return false;
        if (fresh) {
            if (_memory_hooks.context || _vm.memory())
                return false;
            for (const auto &cpu : _vm._cpus)
                if (cpu.get())
                    return false;
        }
        return true;
    }

    vmem *vmm::attach_memory(hv::mmu mmu, const void *machine, const hv_instance_service *service,
                             memory_binding_hooks hooks, const void **provider) noexcept {
        if (!can_bind_memory(true) || !service || !hooks.tag || !hooks.context || !provider)
            return nullptr;
        if (!_vm.bind_memory(mmu, machine))
            return nullptr;
        if (!register_service(service, hooks.context, provider)) {
            if (!_vm.unbind_memory())
                __builtin_trap();
            return nullptr;
        }
        _memory_hooks = hooks;
        return _vm.memory();
    }

    bool vmm::rebind_memory_service(const hv_instance_service *service, const void *tag, void *context,
                                    const void **provider) noexcept {
        if (!can_bind_memory(false) || !service || !tag || tag != _memory_hooks.tag || !context ||
            context != _memory_hooks.context || !provider)
            return false;
        return register_service(service, context, provider);
    }

}  // namespace syle
