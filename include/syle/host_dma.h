#ifndef SYLE_HOST_DMA_H
#define SYLE_HOST_DMA_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Trusted, sorted non-overlapping 2 MiB-aligned IOVA ranges below 8 GiB.
 * Each page array supplies nonzero aligned host physical addresses in order.
 * Arrays are borrowed synchronously during setup; backing pages must stay
 * pinned while DMA can occur. Caller owns device quiescence and memory. */
struct host_dma_range { uint64_t iova; const uint64_t *pages; size_t page_count; };

struct host_dma_device {
    uint8_t bus;
    uint8_t dev;
    uint8_t fn;
};

/* Native segment-0 DMA isolation. Unassigned devices retain host passthrough.
 * Current backend is Intel VT-d. This interface does not transfer RAM ownership
 * or automatically roll back allocations. Failed enable may retain hardware state;
 * quiesce devices and call disable before releasing their mapped memory. */
bool host_dma_device_supported(uint64_t rsdp, uint8_t bus, uint8_t dev, uint8_t fn);
bool host_dma_enable(uint64_t acpi_rsdp, const struct host_dma_device *devs,
                          unsigned count, const struct host_dma_range *ranges, size_t range_count);
/* Caller must first quiesce assigned devices. False retains pending hardware
 * state for retry; do not release mapped memory or start another domain. */
bool host_dma_disable(void);
/* True also covers partial setup or pages pending release, not just enabled DMA. */
bool host_dma_active(void);
void host_dma_log_status(void);
/* Invalidate context cache and IOTLB on active DRHD unit(s) owning packed
 * segment-0 BDF ((bus<<8)|(dev<<3)|fn), or 0xffffu for all active units.
 * Returns true if no matching unit has hardware state, or every matching
 * active owner completes invalidation. A pending or unverified owner returns
 * false; verified teardown may be retried separately. */
bool host_dma_flush_iotlb(uint16_t bdf);
#ifdef __cplusplus
}
#endif
#endif
