#ifndef SYLE_FIRMWARE_IRQ_LVT_H
#define SYLE_FIRMWARE_IRQ_LVT_H
#include "firmware_irq_apic.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Fixed periodic timer profile. allow_mask selects whether the owner mask may
 * change. Other timer reconfiguration remains unsupported. The caller samples
 * the live clock first and holds stable exclusive mappings and device state.
 * Callback failure or reentry quarantines the session without rollback. */
enum fat_result firmware_irq_lvt_write(bool allow_mask, struct fag_state *,
    struct ftis_session *, uint64_t registers[15], const struct fmm_memory *,
    const struct fat_exit *, bool exclusive, void *context, lei_write write);
#ifdef __cplusplus
}
#endif
#endif
