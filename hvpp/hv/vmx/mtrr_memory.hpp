#ifndef SYLE_HVPP_HV_VMX_MTRR_MEMORY_HPP
#define SYLE_HVPP_HV_VMX_MTRR_MEMORY_HPP

#include <cstdint>

namespace syle::vmx {

    struct mtrr_pair {
        uint64_t base{};
        uint64_t mask{};
    };

    /* Read-only snapshot of CPU MTRR/PAT/CR0 cache policy.
     * fixed[] follows IA32_MTRR_FIX* MSRs 0x250, 0x258, 0x259, 0x268..0x26f. */
    struct mtrr_snapshot {
        static constexpr unsigned max_variable = 256u;

        unsigned physical_bits{};
        unsigned cpu_mtrr{};
        unsigned cpu_pat{};
        uint64_t cap{};
        uint64_t def_type{};
        uint64_t pat{};
        uint64_t cr0{};
        uint64_t fixed[11]{};
        mtrr_pair variable[max_variable]{};

        /* Proves a whole aligned 4 KiB physical page is WB with PAT slot 0.
         * Unsupported or malformed states fail closed. */
        [[nodiscard]] bool is_wb_page(uint64_t physical) const noexcept;

        /* Capture on the CPU performing checks while PAT, MTRRs and CR0 stay fixed. */
        [[nodiscard]] static bool capture(mtrr_snapshot &out) noexcept;

        /* Capture a fresh snapshot and check whether physical is WB. */
        [[nodiscard]] static bool is_current_wb_page(uint64_t physical) noexcept;
    };

}  // namespace syle::vmx

extern "C" {
    bool syle_hv_capture_wb_map(void);
    bool syle_hv_page_is_wb(uint64_t physical);
}

#endif
