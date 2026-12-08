#include "../../../hv/firmware_cpu_profile.h"

namespace {

constexpr uint32_t bit(unsigned n) noexcept {
    return UINT32_C(1) << n;
}

/* No MCA banks, APIC, TSC, MTRR, PAT, PGE, XSAVE or accelerated extensions. */
constexpr uint32_t kBasic = bit(0) | bit(5) | bit(6) | bit(7) | bit(8) | bit(15) | bit(23) | bit(24) | bit(25) | bit(26);
constexpr uint32_t kExt = bit(29);

}  // namespace

bool fcp_efer_allowed(uint64_t v) {
    return !(v & ~UINT64_C(0x500));
}

bool fcp_supported(const fcp_host *h) {
    return h && h->max_basic >= 1 && h->max_extended >= 0x80000008u && h->physical_bits >= 32 && h->physical_bits <= 52 &&
           h->virtual_bits >= 48 && h->virtual_bits <= 57 && (h->basic_edx & kBasic) == kBasic &&
           (h->extended_edx & kExt) == kExt;
}

bool fcp_query(const fcp_host *h, uint32_t leaf, uint32_t sub, fcp_result *out) {
    if (!out || !fcp_supported(h))
        return false;
    fcp_result r{};
    (void)sub; /* All advertised leaves are non-indexed. */
    /* Intel out-of-range inputs return the highest basic leaf. */
    if ((leaf > 1 && leaf < 0x80000000u) || leaf > 0x80000008u)
        leaf = 1;
    switch (leaf) {
        case 0:
            r = fcp_result{1, 0x756e6547u, 0x6c65746eu, 0x49656e69u};
            break;
        case 1:
            r.a = 0x600u;
            r.b = 1u << 16;
            r.d = kBasic;
            break;
        case 0x80000000u:
            r.a = 0x80000008u;
            break;
        case 0x80000001u:
            r.d = kExt;
            break;
        case 0x80000008u:
            r.a = 32u | (48u << 8);
            break;
        default:
            break; /* Reserved extended leaves 2..7. */
    }
    *out = r;
    return true;
}
