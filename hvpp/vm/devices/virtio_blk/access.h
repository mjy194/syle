#ifndef SYLE_VIRTIO_BLOCK_ACCESS_H
#define SYLE_VIRTIO_BLOCK_ACCESS_H
#include <stdbool.h>
/* Separate from copied transport state so callback failure cannot be erased
 * by publishing a staged transport. Caller owns cross-vCPU serialization;
 * busy only detects synchronous reentry. Reset after stopped VM teardown. */
struct firmware_block_access { bool failed, busy; };
#endif
