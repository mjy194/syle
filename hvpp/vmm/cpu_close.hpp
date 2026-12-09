#ifndef SYLE_VMM_CPU_CLOSE_HPP
#define SYLE_VMM_CPU_CLOSE_HPP

struct lvs_state;

namespace syle {
    class vmm;
    [[nodiscard]] bool close_vmm_cpu(vmm *root, unsigned id, ::lvs_state *bank) noexcept;
}  // namespace syle

#endif
