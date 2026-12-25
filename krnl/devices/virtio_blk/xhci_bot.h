#ifndef SYLE_DISK_XHCI_BOT_H
#define SYLE_DISK_XHCI_BOT_H
#include "../host_block_policy.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Polling USB BOT transport. Bind an explicitly selected BDF/root port
 * with exactly the declared capacity and view. No other disk is tried. */
bool syle_xhci_bind(struct vrw_store *, const struct host_block_policy *);
bool syle_xhci_bound_bdf(uint8_t *bus, uint8_t *dev, uint8_t *fn);
bool syle_xhci_mouse_present(void);
bool syle_xhci_mouse_read(uint8_t report[3]);
enum usb_bot_operation { USB_WRITE, USB_SYNC, USB_LOG_WRITE, USB_LOG_SYNC, USB_BOT_OPERATIONS };
struct usb_bot_cost {
    uint64_t commands, bytes, failures, cbw, data, csw, yielded, longest;
    uint64_t barrier_write_ticks, read_drain_ticks, slow_cbw, slow_data;
    uint64_t slow_empty_tsc, slow_seen_tsc;
    uint32_t slow_tag, slow_bytes;
};
void syle_xhci_take_cost(enum usb_bot_operation op, struct usb_bot_cost *out);
uint64_t syle_xhci_write_commands(void);
bool syle_xhci_service(void (*work)(void*),void *context);
void syle_xhci_report_failure(void);
bool syle_xhci_close(void);
bool syle_xhci_dump_log(void);
bool syle_xhci_dump_failure_log(void);
#ifdef __cplusplus
}
#endif
#endif
