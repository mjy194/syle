#pragma once

#include "bsp_exits.h"

namespace syle::vm_runtime {
    // The caller owns the selected BSP lane until the handler returns.
    bool bsp_exit(firmware_vcpu_execution &, const firmware_exit_frame &, const syle_bsp_exit_ops &) noexcept;
    bool bsp_tsc_exit(firmware_vcpu_execution &, uint64_t, const firmware_exit_frame &,
                      const syle_bsp_exit_ops &) noexcept;
    int bsp_profile_msr(uint64_t reason, const firmware_exit_frame &frame, uint64_t gpr[15],
                        const syle_bsp_profile_msr_ops &ops) noexcept;
    lvs_result bsp_e1_run(syle_e1_trace_state &state, const syle_e1_run_ops &ops) noexcept;
    bool bsp_irq_identity(const syle_bsp_irq_identity_ops &ops) noexcept;
    bool bsp_irq_snapshot(const syle_bsp_irq_snapshot_ops &ops, uint64_t &rflags_out,
                          uint32_t &blocking_out, uint32_t &activity_out,
                          uint32_t &primary_out) noexcept;
    bool bsp_dirty_admit(const syle_bsp_dirty_admit_ops &ops) noexcept;
    bool read_debug_gate(uint32_t host_leaf1_edx, bool allow_guest_db, bool legacy_pic_active,
                         bool debug_pf_armed, fcmd_gate &out) noexcept;
    bool irq_snapshot(bool resume, bool log_fresh_gate, lei_snapshot &out, uint32_t &primary_out) noexcept;
    bool cache_maintain(bool &attempted, bool armed_rip, bool (*cache_allowed_fn)(), bool (*maintain_fn)()) noexcept;
    bool bsp_mode_write(const cpu_control_state &current, fcm_register reg, uint64_t value,
                        cpu_control_state &out, const syle_bsp_mode_write_ops &ops) noexcept;
    bool bsp_cr8_access(uint64_t rip, uint64_t q, unsigned len, uint64_t flags,
                        uint64_t blocking, uint64_t pending_debug, uint32_t vector,
                        const syle_bsp_cr8_ops &ops) noexcept;
    bool bsp_round_prepare_nested(bool &idle, const syle_bsp_round_nested_ops &ops) noexcept;
    bool bsp_round_dispatch_primary(uint64_t reason, const syle_bsp_round_dispatch_ops &ops) noexcept;
}  // namespace syle::vm_runtime
