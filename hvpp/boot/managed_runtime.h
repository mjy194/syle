#ifndef SYLE_BOOT_MANAGED_RUNTIME_H
#define SYLE_BOOT_MANAGED_RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include "../../hv/linux_host_clock_runtime.h"

uint64_t syle_managed_hash(uint64_t h, const void *data, size_t len);

bool syle_managed_hash_vmcs_fields(uint64_t h, const uint32_t *fields, size_t count, void *ctx,
                                   bool (*vmread)(void *ctx, uint32_t field, uint64_t *value), uint64_t *out);

bool syle_managed_clock_sample_ns(const struct lhcr_source *src, uint64_t *out);

#ifdef __cplusplus
}
#endif
#endif /* SYLE_BOOT_MANAGED_RUNTIME_H */
