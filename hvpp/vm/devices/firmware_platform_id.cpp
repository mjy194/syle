#include "../../../hv/firmware_platform_id.h"

namespace {

constexpr bool canonical(uint64_t v) noexcept {
    return (v >> 47) == 0 || (v >> 47) == 0x1ffffu;
}

}  // namespace

bool fpid_read(uint32_t signature, uint32_t msr, uint64_t *value) {
    if (!value || signature != UINT32_C(0x0600) || msr != UINT32_C(0x17))
        return false;
    *value = 0;
    return true;
}

bool fpid_apply(fpid_state *s, uint32_t signature, bool intel_vendor, uint64_t g[15], uint64_t rip, unsigned length,
                unsigned cpl, uint32_t reason, const uint8_t *instruction, size_t available, bool exclusive, void *ctx,
                bool (*write)(void *, uint32_t, uint64_t)) {
    if (!exclusive || !s || s->failed)
        return false;
    uint64_t value = 0;
    if (!g || !intel_vendor || !write || !instruction || available < 2 || length != 2 || cpl || reason != 31 ||
        instruction[0] != 0x0f || instruction[1] != 0x32 || !canonical(rip) || rip > UINT64_MAX - 2 ||
        !canonical(rip + 2) || !fpid_read(signature, static_cast<uint32_t>(g[2]), &value) || !write(ctx, 0x681e, rip + 2)) {
        s->failed = true;
        return false;
    }
    g[0] = static_cast<uint32_t>(value);
    g[3] = static_cast<uint32_t>(value >> 32);
    return true;
}
