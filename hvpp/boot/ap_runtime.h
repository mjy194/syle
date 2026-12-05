#ifndef SYLE_BOOT_AP_RUNTIME_H
#define SYLE_BOOT_AP_RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include "../../hv/firmware_cpu_profile.h"

bool syle_ap_imcr_io(uint64_t g[15], uint64_t rip, uint64_t qualification, unsigned len, uint8_t *imcr_index,
                     uint8_t *imcr, void *ctx, size_t (*io_fetch)(void *ctx, uint64_t rip, uint8_t bytes[15]),
                     bool (*vmwrite)(void *ctx, uint32_t field, uint64_t value));

void syle_ap_cpu_identity(uint32_t leaf, uint32_t sub, unsigned id, unsigned vcpu_count, bool advertise_topology,
                          struct fcp_result *r);

bool syle_ap_clock_read_exit(uint64_t reason, void *ctx,
                             bool (*vmread)(void *ctx, uint32_t field, uint64_t *value));

bool syle_ap_nested_register_exit(uint64_t reason, void *ctx,
                                  bool (*vmread)(void *ctx, uint32_t field, uint64_t *value));

#ifdef __cplusplus
}
#endif
#endif /* SYLE_BOOT_AP_RUNTIME_H */
