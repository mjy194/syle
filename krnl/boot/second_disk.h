#ifndef SYLE_KRNL_SECOND_DISK_H
#define SYLE_KRNL_SECOND_DISK_H
#include "../../include/syle/host_block.h"

#ifdef SYLE_MULTI_VM
#ifdef __cplusplus
extern "C" {
#endif
/* One synchronous volatile binding. Preserve across pause, close on destroy. */
bool host_second_disk_bind(struct host_block_binding *out);
#ifdef SYLE_VM_POOL
bool host_third_disk_bind(struct host_block_binding *out);
#endif
#ifdef __cplusplus
}
#endif
#endif
#endif
