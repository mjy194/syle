#ifndef SYLE_FIRMWARE_CONTROL_H
#define SYLE_FIRMWARE_CONTROL_H
#include <stdbool.h>
#include <stdint.h>
#include "../../include/syle/guest_control.h"

/* Per-VM management state. Serialized by the management owner; execution
 * must be quiescent before resetting queues. Preserve generation and resource
 * ownership across cleanup failures and fresh guest initialization. */
struct firmware_control {
    bool installed, owned, prepared, running, failed, paused;
    uint64_t generation, baseline_pages, entries_at_stop, stop_hash;
    uint64_t rx_sent, rx_delivered, tx_produced, tx_received;
    unsigned rx_head, rx_count, tx_head, tx_count;
    uint8_t rx[16], tx[4096];
};
static inline void firmware_control_reset_io(struct firmware_control *s) {
    s->rx_head = s->rx_count = s->tx_head = s->tx_count = 0;
    s->rx_sent = s->rx_delivered = s->tx_produced = s->tx_received = 0;
}
static inline int firmware_control_send(struct firmware_control *s, uint8_t b) {
    if (!s->prepared || s->failed) return -SYLE_GUEST_EBACKEND;
    if (s->rx_count == sizeof s->rx) return -SYLE_GUEST_EBUSY;
    s->rx[(s->rx_head + s->rx_count) % sizeof s->rx] = b;
    s->rx_count++; s->rx_sent++;
    return 0;
}
static inline int firmware_control_recv(struct firmware_control *s) {
    if (!s->prepared) return -SYLE_GUEST_EBACKEND;
    if (!s->tx_count) return -SYLE_GUEST_EBUSY;
    uint8_t b = s->tx[s->tx_head];
    s->tx_head = (s->tx_head + 1) % sizeof s->tx;
    s->tx_count--; s->tx_received++;
    return b;
}
static inline int firmware_control_space(const struct firmware_control *s) {
    return s->prepared && !s->failed ? (int)(sizeof s->rx - s->rx_count)
                                    : -SYLE_GUEST_EBACKEND;
}
/* Guest output remains readable after a backend failure. A full TX queue
 * rejects the byte without changing state; execution handles that failure. */
static inline bool firmware_control_emit(struct firmware_control *s, uint8_t b) {
    if (s->tx_count == sizeof s->tx) return false;
    s->tx[(s->tx_head + s->tx_count) % sizeof s->tx] = b;
    s->tx_count++; s->tx_produced++;
    return true;
}
static inline bool firmware_control_peek(const struct firmware_control *s, uint8_t *b) {
    if (!s->rx_count) return false;
    *b = s->rx[s->rx_head];
    return true;
}
/* Call only after the virtual UART accepted the byte returned by peek. */
static inline void firmware_control_consume(struct firmware_control *s) {
    s->rx_head = (s->rx_head + 1) % sizeof s->rx;
    s->rx_count--; s->rx_delivered++;
}
#endif
