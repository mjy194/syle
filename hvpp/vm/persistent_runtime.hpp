#ifndef SYLE_VM_PERSISTENT_RUNTIME_HPP
#define SYLE_VM_PERSISTENT_RUNTIME_HPP
#include "persistent_runtime.h"
namespace syle::vm_runtime {
bool persistent_init(host_block_binding &backing, vrwt &disk, vro_io io, const uint8_t *seed, size_t n, bool retain_backing, host_block_binding *boot_store, bool enable_deferred, const syle_persistent_block_ops &ops) noexcept;
bool persistent_store_close(host_block_binding &backing, const syle_persistent_block_ops &ops) noexcept;
bool persistent_irq(bool legacy_ready, pic_master_04 *master, bool level, void *ioapic_ctx, bool (*ioapic_irq5)(void *, bool), bool (*pic_level5)(pic_master_04 *, uintptr_t, bool)) noexcept;
bool persistent_busy(const host_block_binding &backing, const firmware_block_work *work, const vrwt *disk, const syle_persistent_work_ops &ops) noexcept;
bool persistent_service(host_block_binding &backing, firmware_block_work *work, vrwt *disk, void (*job)(void *), void *job_ctx, const syle_persistent_work_ops &ops) noexcept;
bool persistent_drain(host_block_binding &backing, firmware_block_work *work, vrwt *disk, void (*job)(void *), void *job_ctx, const syle_persistent_work_ops &ops) noexcept;
bool persistent_cpu_reset(firmware_platform_control &control, host_block_binding &backing, uint64_t *regs, uint64_t rip, uint64_t q, unsigned len, const syle_persistent_platform_io &io) noexcept;
bool persistent_cpu_config_probe(firmware_platform_control &control, host_block_binding &backing, uint64_t g[15], uint64_t rip, uint64_t q, unsigned len, const syle_persistent_platform_io &io) noexcept;
}
#endif
