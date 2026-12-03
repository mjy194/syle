#include "compat/legacy_bridge.hpp"
#include "vmm.hpp"
#include "hv/cpu_abi.h"
namespace syle {
bool vmm::bind_cpu(unsigned id, lvs_state* bank) noexcept {
    if (!bank || id >= SYLE_GUEST_MAX_VCPUS || _manager_closed || _transitioning ||
        _phase != HV_INSTANCE_ENABLED || !bank->ready || bank->host_dirty) return false;
    auto& slot = _vm._cpus[id];
    if (auto* existing = slot.get()) return existing->owns(bank) && bank->execution == existing;
    if (bank->execution) return false;
    slot.construct(id, *bank, _vm._memory);
    return true;
}
bool vmm::close_cpu(unsigned id, lvs_state* bank) noexcept {
    if (!bank || id >= SYLE_GUEST_MAX_VCPUS) return false;
    auto& slot = _vm._cpus[id];
    auto* cpu = slot.get();
    if (!cpu) return !bank->execution;
    if (!cpu->owns(bank) || !cpu->close()) return false;
    slot.reset();
    return true;
}
}
extern "C" bool syle_vm_bind_cpu(unsigned id, lvs_state* bank) {
    return syle::management().bind_cpu(id, bank);
}
extern "C" bool syle_vm_close_cpu(unsigned id, lvs_state* bank) {
    return syle::management().close_cpu(id, bank);
}
