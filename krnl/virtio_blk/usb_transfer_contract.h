#ifndef SYLE_KRNL_USB_TRANSFER_CONTRACT_H
#define SYLE_KRNL_USB_TRANSFER_CONTRACT_H
#include <stdbool.h>
#include <stdint.h>

#define CC_SUCCESS 1u
#define CC_SHORT_PKT 13u

/* For a verified terminal success or a single-TRB short reply, the
 * Transfer Event's non-Event-Data length is the residual byte count. */
static inline bool xhci_transfer_bytes(unsigned code, uint32_t residual,
                                       uint32_t expected, bool allow_short,
                                       uint32_t *actual) {
    if (code == CC_SUCCESS && residual == 0u) {
        *actual = expected;
        return true;
    }
    if (code == CC_SHORT_PKT && allow_short && residual && residual <= expected) {
        *actual = expected - residual;
        return true;
    }
    return false;
}

static inline uint32_t bot_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Called only after an exact 13-byte CSW completion. The BOT residue
 * reconciles the data phase against the controller's actual byte count.
 * Variable responses may pad unused bytes, which are never consumed. */
static inline bool bot_csw_status(const uint8_t csw[13], uint32_t tag,
                                  uint32_t expected, uint32_t actual, bool variable_reply,
                                  uint8_t *status) {
    const uint32_t left = bot_le32(csw+8u);
    if (bot_le32(csw) != 0x53425355u || bot_le32(csw+4u) != tag ||
        actual > expected || left > expected || expected-left > actual ||
        (!variable_reply && (actual != expected || left != 0u)) || csw[12] > 1u)
        return false;
    *status = csw[12];
    return true;
}
#endif
