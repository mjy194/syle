#ifndef SYLE_HV_VMX_NESTED_VMCS_STATE_HPP
#define SYLE_HV_VMX_NESTED_VMCS_STATE_HPP

#include <cstdint>

#include "vmx_nested_vmcs_state.h"

namespace syle::vmx {

    [[nodiscard]] bool batch_add(nested_vmcs_batch &batch, uint32_t field, uint64_t value) noexcept;
    [[nodiscard]] bool event_has_len(uint64_t info) noexcept;
    [[nodiscard]] bool event_valid(uint64_t info) noexcept;
    [[nodiscard]] bool reentry_event(nested_l1_context &ctx, const vmx_nested_vmcs_io &io) noexcept;
    [[nodiscard]] bool reflect_host(nested_l1_context &ctx, const vmx_nested_vmcs_io &io) noexcept;
    [[nodiscard]] bool save_exit(nested_l1_context &ctx, const vmx_nested_vmcs_io &io,
                                 const uint32_t *plan_encodings, unsigned plan_count) noexcept;
    [[nodiscard]] bool sync_irq_window(nested_l1_context &ctx, const vmx_nested_vmcs_io &io,
                                       uint64_t vmcs12_primary, bool want) noexcept;

}  // namespace syle::vmx
#endif /* SYLE_HV_VMX_NESTED_VMCS_STATE_HPP */
