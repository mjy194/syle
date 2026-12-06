#ifndef SYLE_VIRTIO_BLOCK_WORK_H
#define SYLE_VIRTIO_BLOCK_WORK_H
#include "rw_transport.h"
#ifdef __cplusplus
extern "C" {
#endif
/* VM-owned work, retained until the host task finishes. Never reset while
 * its binding owns pending work. Counters are diagnostic elapsed TSC ticks,
 * not device timing or queue admission state. */
struct firmware_block_work {
    bool checkpoint_pending, active, shutdown_barrier, checkpoint_failed;
    const char *failure;
    uint64_t ticks, max_ticks;
};
struct firmware_block_work_ops {
    void *context;
    bool (*checkpoint)(void *);
    bool (*irq)(void *,bool);
    uint64_t (*clock)(void *);
    void (*shutdown_flushed)(void *);
};
/* All callbacks and referenced objects remain live across cooperative yield.
 * Caller serializes execution and never resets the work/device in a callback.
 * Complete at most one checkpoint, shutdown barrier or virtqueue request.
 * Device failure is published on disk; checkpoint failure remains separately
 * reportable. Host task completion is distinct from operation success. */
void firmware_block_work_run(struct firmware_block_work *,struct vrwt *,
                            const struct vrw_store *,const struct firmware_block_work_ops *);
bool firmware_block_work_busy(const struct firmware_block_work *,const struct vrwt *);
bool firmware_block_work_service(struct firmware_block_work *,struct vrwt *,
                                struct host_block_binding *,void (*job)(void*),void *context);
#ifdef __cplusplus
}
#endif
#endif
