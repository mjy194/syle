#ifndef SYLE_HV_VMX_NESTED_INSN_HPP
#define SYLE_HV_VMX_NESTED_INSN_HPP

#include <cstdint>

#include "vmx_nested_insn.h"

namespace syle::vmx {

    /* Freestanding C++20 L1 VMX instruction executor & VMCS12 parking/switch engine. */
    [[nodiscard]] bool execute_root_instruction(const vmx_nested_insn_io &io, uint64_t reason, uint64_t rip,
                                                uint64_t len, uint64_t qualification, uint64_t flags) noexcept;

    [[nodiscard]] bool read_nested_msr(const vmx_nested_insn_io &io, uint32_t msr, uint64_t &value) noexcept;

}  // namespace syle::vmx
#endif /* SYLE_HV_VMX_NESTED_INSN_HPP */
