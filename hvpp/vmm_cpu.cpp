#include "hv/abi/cpu_abi.h"
#include "vmm.hpp"

namespace syle {

    bool vmm::bind_cpu(unsigned id, lvs_state *bank) noexcept {
        if (!bank || id >= SYLE_GUEST_MAX_VCPUS || _manager_closed || _transitioning || _vm._step_tx.is_busy() ||
            _phase != HV_INSTANCE_ENABLED || !bank->ready || bank->host_dirty)
            return false;
        auto &slot = _vm._cpus[id];
        if (auto *existing = slot.get()) {
            if (!existing->owns(bank) || bank->execution != existing)
                return false;
            if (_hv.is_ready() && _memory_hooks.stage2 && !existing->has_hv_cpu())
                return false;
            _vm.irq().admit_cpu(id);
            (void)existing->bind_vlapic(_vm.irq().lapic(id));
            return true;
        }
        if (bank->execution)
            return false;
        slot.construct(id, *bank, _vm.memory());
        if (_hv.is_ready() && _memory_hooks.stage2) {
            if (slot.get()->attach_hv(_hv, *_memory_hooks.stage2) != hv_status::ok) {
                if (!slot.get()->close())
                    __builtin_trap();
                slot.reset();
                return false;
            }
        }
        _vm.irq().admit_cpu(id);
        (void)slot.get()->bind_vlapic(_vm.irq().lapic(id));
        return true;
    }

    bool vmm::close_cpu(unsigned id, lvs_state *bank) noexcept {
        if (!bank || id >= SYLE_GUEST_MAX_VCPUS || _vm._step_tx.is_busy())
            return false;
        auto &slot = _vm._cpus[id];
        auto *cpu = slot.get();
        if (!cpu)
            return !bank->execution;
        if (!cpu->owns(bank) || !cpu->close())
            return false;
        slot.reset();
        _vm.irq().remove_cpu(id);
        return true;
    }

}  // namespace syle
