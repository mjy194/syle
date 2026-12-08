#ifndef SYLE_HVPP_HV_VMX_VMX_PROBE_HPP
#define SYLE_HVPP_HV_VMX_VMX_PROBE_HPP

#include <cstdint>

namespace syle::vmx {

    struct caps {
        uint64_t feature_control{};
        uint64_t basic{};
        uint64_t cr0_fixed0{};
        uint64_t cr0_fixed1{};
        uint64_t cr4_fixed0{};
        uint64_t cr4_fixed1{};
        uint64_t cr0{};
        uint64_t cr4{};
    };

    /* Pure capability gate; returns nullptr when VMX capabilities pass,
     * otherwise a static diagnostic reason string. */
    [[nodiscard]] const char *check_caps(const caps &c) noexcept;

    /* Read-only CPUID/MSR capability probe and diagnostic log output. */
    void probe() noexcept;

}  // namespace syle::vmx

#endif
