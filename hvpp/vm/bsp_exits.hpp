#pragma once

#include "bsp_exits.h"

namespace syle::vm_runtime {
    // The caller owns the selected BSP lane until the handler returns.
    bool bsp_exit(firmware_vcpu_execution &, const firmware_exit_frame &, const syle_bsp_exit_ops &) noexcept;
    bool bsp_tsc_exit(firmware_vcpu_execution &, uint64_t, const firmware_exit_frame &,
                      const syle_bsp_exit_ops &) noexcept;
    int bsp_profile_msr(uint64_t reason, const firmware_exit_frame &frame, uint64_t gpr[15],
                        const syle_bsp_profile_msr_ops &ops) noexcept;
}  // namespace syle::vm_runtime
