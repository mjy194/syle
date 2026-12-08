#include "policy.h"

namespace {

constexpr uint32_t kBasicEdx = (1u << 0) | (1u << 3) | (1u << 4) | (1u << 5) | (1u << 6) | (1u << 8) | (1u << 13) |
                               (1u << 15) | (1u << 24) | (1u << 25) | (1u << 26);
constexpr uint32_t kExtEdx = (1u << 11) | (1u << 20) | (1u << 29);

}  // namespace

bool lvp_cpu_supported(const lvp_cpu_features *h) {
    return h && h->physical_bits >= 32 && h->physical_bits <= 52 && (h->basic_edx & kBasicEdx) == kBasicEdx &&
           (h->extended_edx & kExtEdx) == kExtEdx;
}

bool lvp_cpuid(const lvp_cpu_features *h, uint32_t leaf, uint32_t sub, lvp_cpuid_result *out) {
    if (!out || !lvp_cpu_supported(h))
        return false;
    lvp_cpuid_result r{};
    (void)sub;
    switch (leaf) {
        case 0:
            r.a = 1;
            r.b = 0x756e6547u;
            r.d = 0x49656e69u;
            r.c = 0x6c65746eu;
            break;
        case 1:
            r.a = 0x00000600u;
            r.b = 1u << 16;
            r.d = kBasicEdx;
            break;
        case 0x80000000u:
            r.a = 0x80000008u;
            break;
        case 0x80000001u:
            r.d = kExtEdx;
            break;
        case 0x80000008u:
            r.a = 32u | (48u << 8);
            break;
        default:
            break;
    }
    *out = r;
    return true;
}

bool lvp_guest_cr0(uint64_t v) {
    constexpr uint64_t kRequired = 0x80000031u;
    constexpr uint64_t kAllowed = 0x8005003bu;
    return (v & kRequired) == kRequired && !(v & ~kAllowed);
}

bool lvp_guest_cr4(uint64_t v) {
    return (v & 0x20u) && !(v & ~UINT64_C(0x6b0));
}
