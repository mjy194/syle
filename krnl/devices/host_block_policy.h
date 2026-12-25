#ifndef SYLE_KRNL_HOST_BLOCK_POLICY_H
#define SYLE_KRNL_HOST_BLOCK_POLICY_H

#include "platform_policy.h"
#include "../../include/syle/host_block.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Explicit synchronous binding for normal boot. No discovery fallback.
 * In volatile mode flush accepts data only for the lifetime of this binding. */
bool host_block_bind_selected(struct host_block_binding *, const struct host_block_policy *);

#ifdef __cplusplus
}
#endif

static inline bool host_block_policy_valid(const struct host_block_policy *p) {
    if (!p || !p->expected_sectors || p->expected_sectors > UINT64_C(0xffffffff))
        return false;
    if (p->transport == HOST_BLOCK_ATA)
        return p->bdf == 0x28u && !p->port && p->view == HOST_BLOCK_WHOLE &&
               !p->first && !p->count && !p->gpt_id_lo && !p->gpt_id_hi;
    if (p->transport != HOST_BLOCK_XHCI || p->bdf > 0xffffu || !p->port || p->port > 255u)
        return false;
    const bool has_identity = p->gpt_id_lo || p->gpt_id_hi;
    if (p->view == HOST_BLOCK_WHOLE)
        return !p->first && !p->count && (!p->persistent || has_identity);
    return p->view == HOST_BLOCK_GPT && has_identity && p->first &&
           p->first < p->expected_sectors && p->count &&
           p->count <= p->expected_sectors - p->first;
}

#endif
