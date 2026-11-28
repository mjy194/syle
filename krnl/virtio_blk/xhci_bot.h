#ifndef SYLE_DISK_XHCI_BOT_H
#define SYLE_DISK_XHCI_BOT_H
#include "rw_backend.h"
/* Polling PCI xHCI + USB Mass Storage (SCSI Bulk-Only Transport) backing store.
 * Scans all xHCI controllers (class 0x0c0330), binds the first USB BOT disk.
 * If the disk has a GPT partition named "SYLE-WIN11", I/O is strictly confined
 * to that partition. On bare metal, a "SYLE-WIN11" partition is required; in
 * QEMU/KVM testing, an unpartitioned/direct guest disk image is also accepted. */
bool syle_xhci_bind(struct vrw_store *out);
bool syle_xhci_bound_bdf(uint8_t *bus, uint8_t *dev, uint8_t *fn);
bool syle_xhci_close(void);
void syle_xhci_dump_log(void);
#endif
