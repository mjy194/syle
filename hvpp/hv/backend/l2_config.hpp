#pragma once

#include <hv/hv_types.hpp>

namespace syle {

    // Backend-shared nested L2 entry state used by hvcpu and concrete backends.
    struct hv_nested_l2_config {
            hv_gprs gprs{};
            hv_sregs sregs{};
            uint64_t cr0_mask{};
            uint64_t cr4_mask{};
            uint64_t cr0_read_shadow{};
            uint64_t cr4_read_shadow{};
            uint64_t eptp{};
            uint32_t pin_controls{};
            uint32_t proc_controls{};
            uint32_t proc_controls2{};
            uint32_t exit_controls{};
            uint32_t entry_controls{};
            uint32_t exception_bitmap{};
            uint32_t activity_state{};
            uint32_t interruptibility{};
            uint32_t entry_intr_info{};
            uint32_t entry_err_code{};
            uint32_t entry_insn_len{};
            uint32_t preempt_timer{};
            bool has_controls{};
            bool has_eptp{};
            bool has_entry_intr{};
            bool has_preempt_timer{};
    };

}  // namespace syle
