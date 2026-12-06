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
struct firmware_vm;
void syle_persistent_job(struct firmware_vm *, const struct firmware_block_work_ops *);
struct syle_persistent_platform_io {
 struct firmware_vm *vm;
 size_t (*io_fetch)(uint64_t, uint8_t[15]);
 bool (*vmread)(uint32_t, uint64_t *);
 bool (*vmwrite)(void *, uint32_t, uint64_t);
 bool (*drain)(struct firmware_vm *);
};
bool syle_persistent_init(struct host_block_binding *, struct vrwt *, struct vro_io, const uint8_t *, size_t, bool, struct host_block_binding *, bool);
bool syle_persistent_irq(bool, struct pic_master_04 *, bool, void *, bool (*)(void *, bool), bool (*)(struct pic_master_04 *, uintptr_t, bool));
bool syle_persistent_busy(const struct firmware_vm *);
bool syle_persistent_service(struct firmware_vm *, void (*job)(void *));
bool syle_persistent_drain(struct firmware_vm *, void (*job)(void *));
bool syle_persistent_cpu_reset(struct firmware_platform_control *, struct host_block_binding *, uint64_t *, uint64_t, uint64_t, unsigned, const struct syle_persistent_platform_io *);
bool syle_persistent_cpu_config_probe(struct firmware_platform_control *, struct host_block_binding *, uint64_t[15], uint64_t, uint64_t, unsigned, const struct syle_persistent_platform_io *);
#ifdef __cplusplus
}
#endif
#endif
