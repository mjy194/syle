#include "cpu_commit.h"

namespace {

constexpr bool canonical(uint64_t x) noexcept {
    return (x >> 47) == 0 || (x >> 47) == 0x1ffffu;
}

}  // namespace

bool lcpu_host_valid(uint32_t max, uint32_t b, uint32_t c, uint32_t d, uint32_t ext, const lvp_cpu_features *h) {
    return max >= 1 && b == 0x756e6547u && c == 0x6c65746eu && d == 0x49656e69u && ext >= 0x80000008u &&
           lvp_cpu_supported(h);
}

bool lcpu_apply(uint64_t gpr[15], uint64_t rip, unsigned cpl, uint64_t reason, unsigned length,
                const lvp_cpu_features *h, void *ctx, bool (*write)(void *, uint32_t, uint64_t)) {
    if (!gpr || !write || cpl || reason != 10 || length != 2 || !canonical(rip) || rip > UINT64_MAX - 2 ||
        !canonical(rip + 2))
        return false;
    lvp_cpuid_result r{};
    if (!lvp_cpuid(h, static_cast<uint32_t>(gpr[0]), static_cast<uint32_t>(gpr[2]), &r))
        return false;
    if (!write(ctx, 0x681e, rip + 2))
        return false;
    gpr[0] = r.a;
    gpr[1] = r.b;
    gpr[2] = r.c;
    gpr[3] = r.d;
    return true;
}
