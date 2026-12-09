#include "hv/cpu_abi.h"
#include "vmm.hpp"

namespace syle {

    bool vmm::bind_cpu(unsigned id, lvs_state *bank) noexcept {
        if (!bank || id >= SYLE_GUEST_MAX_VCPUS || _manager_closed || _transitioning || _vm._step_tx.is_busy() ||
            _phase != HV_INSTANCE_ENABLED || !bank->ready || bank->host_dirty)
            return false;
        auto &slot = _vm._cpus[id];
        if (auto *existing = slot.get())
            return existing->owns(bank) && bank->execution == existing;
        if (bank->execution)
            return false;
        slot.construct(id, *bank, _vm.memory());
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
        return true;
    }

    bool close_vmm_cpu(vmm *root, unsigned id, lvs_state *bank) noexcept {
        return root && root->close_cpu(id, bank);
    }

}  // namespace syle
