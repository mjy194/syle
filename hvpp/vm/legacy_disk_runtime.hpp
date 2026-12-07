#ifndef SYLE_VM_LEGACY_DISK_RUNTIME_HPP
#define SYLE_VM_LEGACY_DISK_RUNTIME_HPP

#include "legacy_disk_runtime.h"

namespace syle::vm_runtime {
bool ldr_disk_port(uint32_t bar, bool probe, uint8_t command, uint16_t port) noexcept;
bool ldr_disk_bar_valid(uint32_t value, uint32_t console_bar) noexcept;
bool ldr_linux_msr_supported(uint32_t id) noexcept;
bool ldr_pit_tick(uint64_t reference, uint64_t origin, uint64_t pit_hz, uint64_t &tick_out) noexcept;
uint32_t ldr_pic_route_exceptions(uint64_t bitmap, bool intercept_db) noexcept;
bool ldr_pic_after_check(bool staged, unsigned source, bool allow_irq5, uint64_t *irq5_receipts) noexcept;
bool ldr_cs_identity(uint64_t cs, uint64_t ar, bool win_active, bool legacy_pic_active, void *ctx,
                     bool (*vmread)(void *ctx, uint32_t field, uint64_t *value)) noexcept;
bool ldr_is_unpopulated_serial(unsigned port) noexcept;
bool ldr_cpu_msr(uint64_t g[15], uint64_t rip, unsigned reason, unsigned len,
                 const syle_ldr_msr_ops &ops) noexcept;
bool ldr_cpu_invlpg(const uint64_t g[15], uint64_t rip, uint64_t linear, unsigned len,
                    bool scaled_tsc, const syle_ldr_invlpg_ops &ops) noexcept;
bool ldr_managed_input(const syle_ldr_input_ops &ops) noexcept;
}

#endif
