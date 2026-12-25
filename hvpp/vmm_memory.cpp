#include "vmm.hpp"

namespace syle {

    bool vmm::can_bind_memory(bool fresh) const noexcept {
        if (_manager_closed || _transitioning ||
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

    vmem *vmm::attach_memory(domain::slat_view mmu, const void *machine, const hv_instance_service *service,
                             memory_binding_hooks hooks, const void **provider) noexcept {
        // Validate before taking the sole managed view. The fresh MMU can be
        // live already; dropping it is not a valid registration rollback.
        if (!can_bind_memory(true) || !hooks.tag || !hooks.context || !provider ||
            !_hv.accepts_service(service, hooks.context))
            return nullptr;
        if (hooks.domain) {
            // Never pair one Guest's CPU collection with another Guest's MMU.
            if (mmu.bound() || !_vm.bind_managed_memory(*hooks.domain, machine, &_hv))
                return nullptr;
        } else if (!_vm.bind_memory(mmu, machine)) {
            return nullptr;
        }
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

    bool vmm::detach_memory(const void *tag) noexcept {
        if (_manager_closed || (_transitioning && _phase != HV_INSTANCE_DRAINING) ||
            (_phase != HV_INSTANCE_ENABLED && _phase != HV_INSTANCE_DISABLED && _phase != HV_INSTANCE_DRAINING))
            return false;
        if (!_vm.memory() && !_memory_hooks.context)
            return true;
        if (!tag || tag != _memory_hooks.tag)
            return false;
        for (const auto &cpu : _vm._cpus)
            if (cpu.get())
                return false;
        if (!_vm.unbind_memory())
            return false;
        _memory_hooks = {};
        return true;
    }

}  // namespace syle
