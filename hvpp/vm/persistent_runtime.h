#ifndef SYLE_VM_PERSISTENT_RUNTIME_H
#define SYLE_VM_PERSISTENT_RUNTIME_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C++" {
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

#ifdef __cplusplus
namespace syle::vm_runtime {
bool persistent_init(host_block_binding &backing, vrwt &disk, vro_io io, const uint8_t *seed, size_t n, bool retain_backing, host_block_binding *boot_store, bool enable_deferred) noexcept;
bool persistent_irq(bool legacy_ready, pic_master_04 *master, bool level, void *ioapic_ctx, bool (*ioapic_irq5)(void *, bool), bool (*pic_level5)(pic_master_04 *, uintptr_t, bool)) noexcept;
bool persistent_busy(const host_block_binding &backing, const firmware_block_work *work, const vrwt *disk) noexcept;
bool persistent_service(host_block_binding &backing, firmware_block_work *work, vrwt *disk, void (*job)(void *), void *job_ctx) noexcept;
bool persistent_drain(host_block_binding &backing, firmware_block_work *work, vrwt *disk, void (*job)(void *), void *job_ctx) noexcept;
bool persistent_cpu_reset(firmware_platform_control &control, host_block_binding &backing, uint64_t *regs, uint64_t rip, uint64_t q, unsigned len, const syle_persistent_platform_io &io) noexcept;
bool persistent_cpu_config_probe(firmware_platform_control &control, host_block_binding &backing, uint64_t g[15], uint64_t rip, uint64_t q, unsigned len, const syle_persistent_platform_io &io) noexcept;
}
}
#endif /* __cplusplus */

#endif
