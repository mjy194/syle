#ifndef SYLE_DISK_ATA_PIO_H
#define SYLE_DISK_ATA_PIO_H
#include "../../include/syle/host_block.h"
/* Nondefault nested-KVM fixture only: fixed PIIX3 IDE at00:05.0, primary
 * master, serial SYLE-PERSIST-0001, LBA28 capacity. ATA interrupts disabled.
 * Windows can use primary-channel DMA through a supervisor-owned bounce buffer.
 * The outer runner must admit this exact file/device graph before starting L1. Never use against a physical host disk. */
bool syle_ata_bind(struct vrw_store*);
/* Flush and relinquish the synchronous storage binding after guest quiescence.
 * Failure retains ownership; success is idempotent and permits a fresh bind. */
bool syle_ata_close(void);
#endif
