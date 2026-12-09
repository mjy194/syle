#include "../../../hv/firmware_active_cpu_de.h"
#include "cpu_model.hpp"

namespace {
constexpr syle::cpu_model kModel{syle::cpu_model_cfg::firmware_apic_de()};
syle::host_caps to_caps(const fcp_host *h) noexcept {
    return {h->max_basic, h->max_extended, h->basic_edx, h->extended_edx,
            static_cast<uint8_t>(h->physical_bits > 255u ? 255u : h->physical_bits),
            static_cast<uint8_t>(h->virtual_bits > 255u ? 255u : h->virtual_bits)};
}
}  // namespace

bool fcad_supported(const fcp_host *h) {
    return h && kModel.supported(to_caps(h));
}

bool fcad_query(const fcp_host *h, uint32_t leaf, uint32_t sub, fcp_result *out) {
    if (!out || !h)
        return false;
    syle::cpuid_leaf r{};
    if (!kModel.cpuid(to_caps(h), leaf, sub, r))
        return false;
    *out = {r.eax, r.ebx, r.ecx, r.edx};
    return true;
}
