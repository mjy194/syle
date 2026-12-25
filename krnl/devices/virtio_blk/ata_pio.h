#ifndef SYLE_DISK_ATA_PIO_H
#define SYLE_DISK_ATA_PIO_H
#include "../host_block_policy.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Explicit fixed PIIX3 IDE at 00:05.0, primary master, with matching
 * fixture serial and capacity. ATA interrupts disabled. */
bool syle_ata_bind(struct vrw_store *, const struct host_block_policy *);
/* Read-only IDENTIFY probe of QEMU PIIX3 IDE 00:05.0 (SYLE-PERSIST-0001). */
bool syle_ata_probe_kvm_sectors(uint64_t *out_sectors);
/* Flush and relinquish the synchronous storage binding after guest quiescence.
 * Failure retains ownership; success is idempotent and permits a fresh bind. */
bool syle_ata_close(void);
#ifdef __cplusplus
}
#endif
#endif
