#ifndef SYLE_HV_VMX_NESTED_SHADOW_EPT_HPP
#define SYLE_HV_VMX_NESTED_SHADOW_EPT_HPP

#include <cstdint>

#include "vmx_nested_shadow_ept.h"

namespace syle::vmx {

    [[nodiscard]] bool win_ept_init(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io) noexcept;
    [[nodiscard]] bool win_ept_reset(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io) noexcept;
    void win_ept_drop(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io) noexcept;
    [[nodiscard]] bool windows_wb_ram(const vmx_nested_shadow_ept_io &io, const nested_ept_result &r) noexcept;
    [[nodiscard]] bool win_ept_fill_2m(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io,
                                       uint64_t eptp12, unsigned physical_bits, uint64_t base,
                                       const nested_ept_result &r) noexcept;

}  // namespace syle::vmx
#endif /* SYLE_HV_VMX_NESTED_SHADOW_EPT_HPP */
