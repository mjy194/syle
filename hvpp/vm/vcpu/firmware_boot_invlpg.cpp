#include "../../../hv/firmware_boot_invlpg.h"

bool fbinv_decode(const uint8_t *b, size_t n, unsigned len, const uint64_t regs[16], uint64_t linear) {
    if (!b || !regs || n < len || ((linear >> 47) != 0 && (linear >> 47) != 0x1ffffu))
        return false;
    unsigned at = 0, rex = 0;
    if (len == 4) {
        rex = b[at++];
        if ((rex & 0xf0u) != 0x40u || (rex & 6u))
            return false;
    } else if (len != 3) {
        return false;
    }
    if (b[at++] != 0x0f || b[at++] != 1)
        return false;
    const uint8_t mod = b[at];
    const unsigned base = (mod & 7u) + ((rex & 1u) ? 8u : 0u);
    if ((mod & 0xf8u) != 0x38u || (mod & 7u) == 4u || (mod & 7u) == 5u)
        return false;
    return regs[base] == linear;
}
