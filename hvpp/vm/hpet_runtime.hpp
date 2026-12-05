#ifndef SYLE_VM_HPET_RUNTIME_HPP
#define SYLE_VM_HPET_RUNTIME_HPP

#include "hpet_runtime.h"

namespace syle::vm_runtime {

    bool device_mov_decode_and_validate(bool vmcs_active, const syle_device_mov_exit &e, const uint64_t *g,
                                        guest_mmio_mov &mov, uint64_t base, unsigned max_width,
                                        const syle_device_mov_io &io) noexcept;

    bool hpet_pulse(hpet_delivery &d, const syle_hpet_pulse_io &io) noexcept;

    bool hpet_commit_native(syle_hpet_native_commit &c, uint64_t value) noexcept;
    bool hpet_commit_nested(syle_hpet_nested_commit &c, uint64_t value) noexcept;

}  // namespace syle::vm_runtime

#endif /* SYLE_VM_HPET_RUNTIME_HPP */
