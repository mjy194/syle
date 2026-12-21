#ifndef SYLE_HOST_VIRTIO_TRANSPORT_H
#define SYLE_HOST_VIRTIO_TRANSPORT_H
#include "backend.h"
#ifdef __cplusplus
extern "C" {
#endif
    /* Polling-only legacy PCI function model. Does NOT allocate/route a
     * platform BAR/IRQ, implement CF8/CFC decode or bind any real guest driver. */
    struct vrt {
            struct vro backend;
            struct vro_io io;
            struct vro_block_ops block;
            const uint8_t *disk;
            size_t disk_size;
            uint32_t features, pfn, bar;
            uint16_t command, select;
            uint8_t status, isr;
            bool probe, failed, started, rw;
    };

    bool vrt_init(struct vrt *, struct vro_io, const uint8_t *, size_t);
    bool vrt_init_rw(struct vrt *, struct vro_io, struct vro_block_ops);
    /* Byte/word/dword aligned configuration transactions within 256 bytes.
     * false latches terminal failure. Reads and writes are little endian values. */
    bool vrt_config(struct vrt *, unsigned offset, unsigned width, bool write, uint32_t *);
    /* Absolute IO port; exact register widths only. Caller provides exclusive
     * device/guest ownership through completion of enclosing IO instruction.
     * An instruction-commit failure must terminally stop even after success here. */
    bool vrt_io(struct vrt *, uint16_t port, unsigned width, bool write, uint32_t *);
#ifdef __cplusplus
}
#endif
#endif
