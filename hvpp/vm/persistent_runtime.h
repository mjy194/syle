#ifndef SYLE_VM_PERSISTENT_RUNTIME_H
#define SYLE_VM_PERSISTENT_RUNTIME_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "../../hv/platform/control.h"
#include "../../include/syle/host_block.h"
#include "devices/pic/master.h"
#include "devices/virtio_blk/rw_transport.h"
#include "devices/virtio_blk/work.h"
struct syle_persistent_block_ops {
 bool (*bind)(struct host_block_binding *);
 bool (*take)(struct host_block_binding *, struct host_block_binding *);
 bool (*close)(struct host_block_binding *);
 bool (*init_disk)(struct vrwt *, struct vro_io, struct vrw_store);
};
struct firmware_vm;
void syle_persistent_job(struct firmware_vm *, const struct firmware_block_work_ops *);
struct syle_persistent_work_ops {
 bool (*busy)(const struct firmware_block_work *, const struct vrwt *);
 bool (*service)(struct firmware_block_work *, struct vrwt *, struct host_block_binding *, void (*)(void *), void *);
};
struct syle_persistent_platform_io {
 void *ctx;
 size_t (*io_fetch)(void *, uint64_t, uint8_t[15]);
 bool (*vmread)(void *, uint32_t, uint64_t *);
 bool (*vmwrite)(void *, uint32_t, uint64_t);
 bool (*drain)(void *);
};
bool syle_persistent_init(struct host_block_binding *, struct vrwt *, struct vro_io, const uint8_t *, size_t, bool, struct host_block_binding *, bool, const struct syle_persistent_block_ops *);
bool syle_persistent_store_close(struct host_block_binding *, const struct syle_persistent_block_ops *);
bool syle_persistent_irq(bool, struct pic_master_04 *, bool, void *, bool (*)(void *, bool), bool (*)(struct pic_master_04 *, uintptr_t, bool));
bool syle_persistent_busy(const struct host_block_binding *, const struct firmware_block_work *, const struct vrwt *, const struct syle_persistent_work_ops *);
bool syle_persistent_service(struct host_block_binding *, struct firmware_block_work *, struct vrwt *, void (*)(void *), void *, const struct syle_persistent_work_ops *);
bool syle_persistent_drain(struct host_block_binding *, struct firmware_block_work *, struct vrwt *, void (*)(void *), void *, const struct syle_persistent_work_ops *);
bool syle_persistent_cpu_reset(struct firmware_platform_control *, struct host_block_binding *, uint64_t *, uint64_t, uint64_t, unsigned, const struct syle_persistent_platform_io *);
bool syle_persistent_cpu_config_probe(struct firmware_platform_control *, struct host_block_binding *, uint64_t[15], uint64_t, uint64_t, unsigned, const struct syle_persistent_platform_io *);
#ifdef __cplusplus
}
#endif
#endif
