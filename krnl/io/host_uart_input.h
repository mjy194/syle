#ifndef SYLE_HOST_UART_INPUT_H
#define SYLE_HOST_UART_INPUT_H
#include <stdbool.h>
#include <stdint.h>

enum krnl_uart_rx_status {
    KRNL_UART_RX_EMPTY = -1,
    KRNL_UART_RX_UNAVAILABLE = -2,
    KRNL_UART_RX_LINE_ERROR = -3
};

/* Single polling sample. Never wait for a byte, alter UART configuration,
 * consume the RX register when empty, or hide a host line/overrun error. */
static inline int host_uart_poll(bool available, void *ctx,
                                 uint8_t (*read8)(void *, uint16_t)) {
    if (!available || !read8) return KRNL_UART_RX_UNAVAILABLE;
    uint8_t status = read8(ctx, 0x3fd);
    if (status == 0xff) return KRNL_UART_RX_UNAVAILABLE;
    if (status & 0x1e) return KRNL_UART_RX_LINE_ERROR;
    if (!(status & 1)) return KRNL_UART_RX_EMPTY;
    return read8(ctx, 0x3f8);
}
#endif
