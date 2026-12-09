#include "policy.h"
#include "cpu_model.hpp"

namespace {

constexpr syle::cpu_model kLinuxModel{syle::cpu_model_cfg::conservative_linux()};

syle::host_caps to_caps(const lvp_cpu_features *h) noexcept {
    return {1u, 0x80000008u, h->basic_edx, h->extended_edx,
            static_cast<uint8_t>(h->physical_bits > 255u ? 255u : h->physical_bits), 48u};
}

}  // namespace

bool lvp_cpu_supported(const lvp_cpu_features *h) {
    return h && kLinuxModel.supported(to_caps(h));
}

bool lvp_cpuid(const lvp_cpu_features *h, uint32_t leaf, uint32_t sub, lvp_cpuid_result *out) {
    if (!out || !h)
        return false;
    syle::cpuid_leaf r{};
    if (!kLinuxModel.cpuid(to_caps(h), leaf, sub, r))
        return false;
    *out = {r.eax, r.ebx, r.ecx, r.edx};
    return true;
}

bool lvp_guest_cr0(uint64_t v) {
    return kLinuxModel.cr0_ok(v);
}

bool lvp_guest_cr4(uint64_t v) {
    return kLinuxModel.cr4_ok(v);
}
