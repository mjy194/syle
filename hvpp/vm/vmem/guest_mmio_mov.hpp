#ifndef SYLE_VM_VMEM_GUEST_MMIO_MOV_HPP
#define SYLE_VM_VMEM_GUEST_MMIO_MOV_HPP

#include "../../../hv/guest_mmio_mov.h"

namespace syle::mmio_mov {
    [[nodiscard]] bool decode(const uint8_t *bytes, size_t available, uint64_t rip, const uint64_t gpr[16],
                              guest_mmio_mov *out) noexcept;
    [[nodiscard]] bool load_value(const guest_mmio_mov *plan, uint64_t old_reg, uint64_t loaded,
                                  uint64_t *out) noexcept;
}

#endif
