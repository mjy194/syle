#include "execution_sync.h"

bool syle_execution_quiescent(const syle_execution_sync *sync, const void *vm, const firmware_memory *memory) {
    if (!sync || vm != sync->vm || memory != sync->memory || sync->armed_rip || sync->bsp_dirty)
        return false;
    if (!sync->controller_ready || !sync->controller_ready(sync->ctx))
        return false;
    for (unsigned i = 0; i < sync->host_aps; ++i) {
        if (!sync->host_ap_ready || !sync->host_ap_ready(sync->ctx, i))
            return false;
    }
    for (unsigned i = 0; i < sync->guest_aps; ++i) {
        if (!sync->guest_ap_dirty || sync->guest_ap_dirty(sync->ctx, i))
            return false;
    }
    return true;
}

bool syle_execution_invalidate(const syle_execution_sync *sync, const void *vm, const firmware_memory *memory,
                               uint64_t root) {
    return syle_execution_quiescent(sync, vm, memory) && root == sync->eptp && sync->invalidate &&
           sync->invalidate(sync->ctx, root);
}
