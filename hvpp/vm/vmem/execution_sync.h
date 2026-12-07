#ifndef SYLE_VM_EXECUTION_SYNC_H
#define SYLE_VM_EXECUTION_SYNC_H

#include <stdbool.h>
#include <stdint.h>
#include "../../../hv/firmware_dirty_cas.h"

#ifdef __cplusplus
extern "C" {
#endif

    struct firmware_memory;

    /* Borrowed at the stopped-owner cut. A selected AP may already be stopped. */
    struct syle_execution_sync {
            void *ctx;
            const void *vm;
            const struct firmware_memory *memory;
            uint64_t eptp;
            uint64_t armed_rip;
            bool bsp_dirty;
            unsigned guest_aps, host_aps;
            bool (*controller_ready)(void *);
            bool (*host_ap_ready)(void *, unsigned);
            bool (*guest_ap_dirty)(void *, unsigned);
            bool (*invalidate)(void *, uint64_t);
    };

    bool syle_execution_quiescent(const struct syle_execution_sync *, const void *, const struct firmware_memory *);
    bool syle_execution_invalidate(const struct syle_execution_sync *, const void *, const struct firmware_memory *,
                                   uint64_t);
    enum fwd_cas_result syle_vmem_dirty_cas(void *ctx, uint64_t *entry, uint64_t expected, uint64_t desired);
    enum fwd_cas_result syle_vmem_accessed_cas(void *ctx, uint64_t *entry, uint64_t expected, uint64_t desired);
    bool syle_vmem_cache_barrier(void *ctx);
#ifdef __cplusplus
}
#endif

#endif
