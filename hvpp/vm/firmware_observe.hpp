#ifndef SYLE_VM_FIRMWARE_OBSERVE_HPP
#define SYLE_VM_FIRMWARE_OBSERVE_HPP
#include "firmware_observe.h"
namespace syle::vm_runtime {
bool halt_dispatch(fhl_state &halt, firmware_memory &memory, const syle_halt_io &io, uint64_t apic_reference,
                   uint64_t pending, uint64_t in_service, uint64_t deadline_bus) noexcept;
bool halt_entry_check(const fhl_state &halt, void *ctx,
                      bool (*vmread)(void *ctx, uint32_t field, uint64_t *value)) noexcept;
bool halt_after_entry(fhl_state &halt, bool proven, bool staged, bool accounted, const syle_halt_io &io) noexcept;
unsigned console_matches(const uint8_t *output, unsigned count, const char *word) noexcept;
bool console_dispatch(fcon_state &console, uint64_t gpr[15], uint64_t rip, uint64_t qualification, unsigned len,
                      const syle_console_io &io, bool &emitted, uint8_t &byte) noexcept;
bool console_cpu_config(fcon_state &console, uint32_t pci_address, uint64_t gpr[15], uint64_t rip,
                        uint64_t qualification, unsigned len, const syle_console_io &io) noexcept;
bool console_poll(fcon_state &console, void *io_ctx, uint8_t (*inb)(void *ctx, uint16_t port)) noexcept;
}  // namespace syle::vm_runtime
#endif
