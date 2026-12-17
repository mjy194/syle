#ifndef SYLE_KRNL_PLATFORM_POLICY_H
#define SYLE_KRNL_PLATFORM_POLICY_H

#include <stdbool.h>
#include <stdint.h>

/* Trusted platform configuration. An absent selection grants no access. */
#ifndef SYLE_PLATFORM_BLOCK_TRANSPORT
#define SYLE_PLATFORM_BLOCK_TRANSPORT 0u
#define SYLE_PLATFORM_BLOCK_VIEW 0u
#define SYLE_PLATFORM_BLOCK_PERSIST 0u
#define SYLE_PLATFORM_BLOCK_BDF 0x10000u
#define SYLE_PLATFORM_BLOCK_PORT 0u
#define SYLE_PLATFORM_BLOCK_SECTORS 0u
#define SYLE_PLATFORM_BLOCK_FIRST 0u
#define SYLE_PLATFORM_BLOCK_COUNT 0u
#define SYLE_PLATFORM_BLOCK_GPT_LO 0u
#define SYLE_PLATFORM_BLOCK_GPT_HI 0u
#endif
#ifndef SYLE_PLATFORM_IOMMU_BDF
#define SYLE_PLATFORM_IOMMU_BDF 0x10000u
#endif

enum host_block_transport { HOST_BLOCK_NONE, HOST_BLOCK_ATA, HOST_BLOCK_XHCI };
enum host_block_view { HOST_BLOCK_WHOLE = 1, HOST_BLOCK_GPT };
struct host_block_policy {
    uint32_t transport, view, bdf, port;
    uint64_t expected_sectors, first, count;
    uint64_t gpt_id_lo, gpt_id_hi; /* On-disk GPT disk GUID as two LE words. */
    bool persistent;
};

static inline bool krnl_platform_vtd_authorized(unsigned bus, unsigned dev, unsigned fn) {
    return bus <= 255u && dev <= 31u && fn <= 7u &&
           ((bus << 8) | (dev << 3) | fn) == SYLE_PLATFORM_IOMMU_BDF &&
           (!SYLE_PLATFORM_BLOCK_TRANSPORT || SYLE_PLATFORM_IOMMU_BDF != SYLE_PLATFORM_BLOCK_BDF);
}

#endif
