#ifndef SYLE_VIRTIO_RW_BACKEND_H
#define SYLE_VIRTIO_RW_BACKEND_H
#include "backend.h"
#include "../../../../include/syle/host_block.h"
#ifdef __cplusplus
extern "C" {
#endif
struct vrw {
 struct vro_io io;struct vrw_store store;uint64_t base;
 uint64_t reads,writes,flushes,completions;uint16_t index;
 bool failed,busy,interrupt,writeback;
 unsigned failure_line;
};
bool vrw_init(struct vrw*,struct vro_io,struct vrw_store,uint32_t);
/* One completion per call; transport drains at most128 heads per notify.
 * IN/OUT/FLUSH/GET_ID, no indirect or EVENT_IDX. All descriptor admission
 * precedes mutation. FLUSH and writethrough OUT reach stable storage before completion. */
int vrw_poll(struct vrw*);
#ifdef __cplusplus
}
#endif
#endif
