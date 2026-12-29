#include "vmm.hpp"

namespace vmm {

    bool mgr::slot::can_bind_memory(bool fresh) const noexcept {
        if (_manager_closed || _transitioning ||
            (_phase != HV_INSTANCE_ENABLED && _phase != HV_INSTANCE_DISABLED))
            return false;
        if (fresh) {
            if (_memory_hooks.context || _vm.memory() || _vm.has_any_cpu())
                return false;
        }
        return true;
    }

    syle::vmem *mgr::slot::attach_memory(syle::domain::slat_view mmu, const void *machine,
                                         const hv_instance_service *service, memory_binding_hooks hooks,
                                         const void **provider) noexcept {
        // 先校验参数再接管托管视图；已激活的 MMU 不可在注册失败时静默丢弃。
        if (!can_bind_memory(true) || !hooks.tag || !hooks.context || !provider ||
            !_hv.accepts_service(service, hooks.context))
            return nullptr;
        if (hooks.domain) {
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

    bool mgr::slot::rebind_memory_service(const hv_instance_service *service, const void *tag, void *context,
                                          const void **provider) noexcept {
        if (!can_bind_memory(false) || !service || !tag || tag != _memory_hooks.tag || !context ||
            context != _memory_hooks.context || !provider)
            return false;
        return register_service(service, context, provider);
    }

    bool mgr::slot::detach_memory(const void *tag) noexcept {
        if (_manager_closed || (_transitioning && _phase != HV_INSTANCE_DRAINING) ||
            (_phase != HV_INSTANCE_ENABLED && _phase != HV_INSTANCE_DISABLED &&
             _phase != HV_INSTANCE_DRAINING))
            return false;
        if (!_vm.memory() && !_memory_hooks.context)
            return true;
        if (!tag || tag != _memory_hooks.tag)
            return false;
        if (_vm.has_any_cpu())
            return false;
        if (!_vm.unbind_memory())
            return false;
        _memory_hooks = {};
        return true;
    }

}  // namespace vmm
