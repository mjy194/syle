#ifndef SYLE_BOOT_LEGACY_DISK_RUNTIME_H
#define SYLE_BOOT_LEGACY_DISK_RUNTIME_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
bool syle_ldr_disk_port(uint32_t bar, bool probe, uint8_t command, uint16_t port);
bool syle_ldr_disk_bar_valid(uint32_t value, uint32_t console_bar);
bool syle_ldr_linux_msr_supported(uint32_t id);
bool syle_ldr_pit_tick(uint64_t reference, uint64_t origin, uint64_t pit_hz, uint64_t *tick_out);
uint32_t syle_ldr_pic_route_exceptions(uint64_t bitmap, bool intercept_db);
bool syle_ldr_pic_after_check(bool staged, unsigned source, bool allow_irq5, uint64_t *irq5_receipts);
bool syle_ldr_cs_identity(uint64_t cs, uint64_t ar, bool win_active, bool legacy_pic_active, void *ctx,
                          bool (*vmread)(void *ctx, uint32_t field, uint64_t *value));
bool syle_ldr_is_unpopulated_serial(unsigned port);
#ifdef __cplusplus
}
#endif
#endif
