#ifndef SYLE_BOOT_FIRMWARE_OBSERVE_H
#define SYLE_BOOT_FIRMWARE_OBSERVE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "../../hv/firmware_halt.h"
#include "../vm/devices/pci_serial.h"
struct syle_halt_io {
    void *ctx;
    bool hlt_supported;
    bool (*vmread)(void *ctx, uint32_t field, uint64_t *value);
    bool (*vmwrite)(void *ctx, uint32_t field, uint64_t value);
    void (*log_text)(void *ctx, const char *text);
    void (*log_hex)(void *ctx, uint64_t value);
    void (*on_fatal)(void *ctx);
};
struct syle_console_io {
    void *ctx;
    size_t (*io_fetch)(void *ctx, uint64_t rip, uint8_t bytes[15]);
    bool (*vmwrite)(void *ctx, uint32_t field, uint64_t value);
};
bool syle_halt_dispatch(struct fhl_state *halt, struct firmware_memory *memory, const struct syle_halt_io *io,
                        uint64_t apic_reference, uint64_t pending, uint64_t in_service, uint64_t deadline_bus);
bool syle_halt_entry_check(const struct fhl_state *halt, void *ctx,
                           bool (*vmread)(void *ctx, uint32_t field, uint64_t *value));
bool syle_halt_after_entry(struct fhl_state *halt, bool proven, bool staged, bool accounted,
                           const struct syle_halt_io *io);
unsigned syle_console_matches(const uint8_t *output, unsigned count, const char *word);
bool syle_console_dispatch(struct fcon_state *console, uint64_t gpr[15], uint64_t rip, uint64_t qualification,
                           unsigned len, const struct syle_console_io *io, bool *emitted, uint8_t *byte);
bool syle_console_cpu_config(struct fcon_state *console, uint32_t pci_address, uint64_t gpr[15], uint64_t rip,
                             uint64_t qualification, unsigned len, const struct syle_console_io *io);
bool syle_console_poll(struct fcon_state *console, void *io_ctx, uint8_t (*inb)(void *ctx, uint16_t port));
#ifdef __cplusplus
}
#endif
#endif
