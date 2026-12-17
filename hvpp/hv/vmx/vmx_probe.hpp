#ifndef SYLE_HVPP_HV_VMX_VMX_PROBE_HPP
#define SYLE_HVPP_HV_VMX_VMX_PROBE_HPP

#include <cstdint>

#include <hv/hv_types.hpp>
#include "../backend/hv_backend.hpp"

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

    /* Unified CPUID capability probe shared by vmx::backend::probe and vmx::probe. */
    [[nodiscard]] inline hv_status probe_caps(hv_caps &out) noexcept {
        out = {};
        if (detect_host_vendor() != hv_vendor::intel_vmx)
            return hv_status::unsupported;
        out.vendor = hv_vendor::intel_vmx;
        out.phys_addr_bits = detect_phys_addr_bits();
        return hv_status::ok;
    }

    /* Pure capability gate; returns nullptr when VMX capabilities pass,
     * otherwise a static diagnostic reason string. */
    [[nodiscard]] const char *check_caps(const caps &c) noexcept;

    /* Read-only CPUID/MSR capability probe and diagnostic log output. */
    void probe() noexcept;

}  // namespace syle::vmx

#endif
