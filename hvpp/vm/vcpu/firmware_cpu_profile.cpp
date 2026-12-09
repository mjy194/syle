#include "../../../hv/firmware_cpu_profile.h"
#include "cpu_model.hpp"

namespace {

constexpr syle::cpu_model kBaseModel{syle::cpu_model_cfg::firmware_base()};

syle::host_caps to_caps(const fcp_host *h) noexcept {
    return {
        h->max_basic,
        h->max_extended,
        h->basic_edx,
        h->extended_edx,
        static_cast<uint8_t>(h->physical_bits > 255u ? 255u : h->physical_bits),
        static_cast<uint8_t>(h->virtual_bits > 255u ? 255u : h->virtual_bits),
    };
}

}  // namespace

bool fcp_efer_allowed(uint64_t v) {
    return kBaseModel.efer_ok(v);
}

bool fcp_supported(const fcp_host *h) {
    return h && kBaseModel.supported(to_caps(h));
}

bool fcp_query(const fcp_host *h, uint32_t leaf, uint32_t sub, fcp_result *out) {
    if (!out || !h)
        return false;
    syle::cpuid_leaf r{};
    if (!kBaseModel.cpuid(to_caps(h), leaf, sub, r))
        return false;
    *out = {r.eax, r.ebx, r.ecx, r.edx};
    return true;
}
