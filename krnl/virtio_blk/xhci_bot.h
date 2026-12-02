#ifndef SYLE_DISK_XHCI_BOT_H
#define SYLE_DISK_XHCI_BOT_H
#include "../../include/syle/host_block.h"
/* Polling PCI xHCI + USB Mass Storage (SCSI Bulk-Only Transport) backing store.
 * Scans all xHCI controllers (class 0x0c0330), binds the first USB BOT disk.
 * If the disk has a GPT partition named "SYLE-WIN11", I/O is strictly confined
 * to that partition. On bare metal, a "SYLE-WIN11" partition is required; in
 * QEMU/KVM testing, an unpartitioned/direct guest disk image is also accepted. */
bool syle_xhci_bind(struct vrw_store *out);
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
#endif
