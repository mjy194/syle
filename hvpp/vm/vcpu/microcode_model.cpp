#include "microcode_model.h"

#include "cpu_commit.h"

namespace {

constexpr bool canonical(uint64_t x) noexcept {
    return (x >> 47) == 0 || (x >> 47) == 0x1ffffu;
}

}  // namespace

bool lmc_msr(lmc_state *s, uint64_t g[15], uint64_t rip, unsigned cpl, uint64_t reason, unsigned len, void *ctx,
             bool (*write)(void *, uint32_t, uint64_t)) {
    if (!s || !g || !write || cpl || (reason != 31 && reason != 32) || len != 2 ||
        static_cast<uint32_t>(g[2]) != 0x8bu || !canonical(rip) || rip > UINT64_MAX - 2 || !canonical(rip + 2))
        return false;
    if (reason == 32 && (static_cast<uint32_t>(g[0]) || static_cast<uint32_t>(g[3])))
        return false;
    if (!write(ctx, 0x681e, rip + 2))
        return false;
    if (reason == 32)
        s->loaded = false;
    else {
        g[0] = 0;
        g[3] = 0;
    }
    return true;
}

bool lmc_cpuid(lmc_state *s, uint64_t g[15], uint64_t rip, unsigned cpl, uint64_t reason, unsigned len,
               const lvp_cpu_features *h, void *ctx, bool (*write)(void *, uint32_t, uint64_t)) {
    if (!s || !g)
        return false;
    const uint32_t leaf = static_cast<uint32_t>(g[0]);
    if (!lcpu_apply(g, rip, cpl, reason, len, h, ctx, write))
        return false;
    if (leaf == 1)
        s->loaded = true;
    return true;
}
