#include "vmm.hpp"

namespace {
    int drain_memory(void *context) {
        const auto *binding = static_cast<const syle::mach::firmware_mem_binding *>(context);
        return binding && binding->closed() ? 0 : 1;
    }

    constinit const hv_instance_service memory_service{drain_memory};
}  // namespace

namespace syle {
    mach::firmware_mem_binding *vmm::find_memory(const firmware_memory *memory) noexcept {
        auto *binding = _memory.get();
        return binding && binding->_physical.owns(memory) ? binding : nullptr;
    }

    bool vmm::bind_memory(firmware_memory *memory, const fwm_cpp_lifecycle_ops *ops) noexcept {
        if (!memory || !ops || !ops->context || !ops->can_release || !ops->can_retain || !ops->quiescent ||
            !ops->invalidate || _manager_closed || _transitioning || _vm._step_tx.is_busy() ||
            (_phase != HV_INSTANCE_ENABLED && _phase != HV_INSTANCE_DISABLED))
            return false;
        auto *binding = _memory.get();
        const bool fresh = !binding;
        if (fresh) {
            for (auto &cpu : _vm._cpus)
                if (cpu.get())
                    return false;
            if (!mach::detail::mach_mem::accepts(*memory))
                return false;
            binding = &_memory.construct(*memory, *ops);
            if (!_vm.bind_memory(make_ept_mmu(binding->_tables), ops->context)) {
                _memory.reset();
                return false;
            }
            binding->_logical = _vm.memory();
        }
        if (!binding->_physical.owns(memory) || !binding->_physical.matches(*ops))
            return false;
        const void *provider = nullptr;
        if (!register_service(&memory_service, binding, &provider)) {
            if (fresh) {
                binding->_logical = nullptr;
                if (!_vm.unbind_memory())
                    __builtin_trap();
                _memory.reset();
            }
            return false;
        }
        if (!binding->_physical.bind_provider(provider))
            __builtin_trap();
        return true;
    }
}  // namespace syle
