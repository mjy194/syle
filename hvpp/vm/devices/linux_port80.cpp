#include "../../hv/abi/hw_field.h"
extern "C" {
#include "linux_port80.h"
}

namespace {

    constexpr bool canonical(uint64_t x) noexcept {
        return (x >> 47) == 0u || (x >> 47) == 0x1ffffu;
    }

}  // namespace

extern "C" bool lp80_io(struct lp80_state *s, const uint64_t g[15], uint64_t rip, unsigned cpl, uint64_t reason,
                        uint64_t q, unsigned len, void *ctx, bool (*write)(void *, uint32_t, uint64_t)) {
    if (!s || s->failed)
        return false;
    if (!g || !write || cpl || reason != 30u || (q & ~UINT64_C(0xffff0040)) || (q >> 16) != 0x80u ||
        ((q & 64u) ? len != 2u : (len != 1u || static_cast<uint16_t>(g[3]) != 0x80u)) || !canonical(rip) ||
        rip > UINT64_MAX - len || !canonical(rip + len) || s->writes == UINT64_MAX) {
        s->failed = true;
        return false;
    }
    lp80_state next = *s;
    next.last = static_cast<uint8_t>(g[0]);
    next.writes++;
    if (!write(ctx, syle_hw_field_id(SYLE_HW_GUEST_RIP), rip + len)) {
        s->failed = true;
        return false;
    }
    *s = next;
    return true;
}
