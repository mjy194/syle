#ifndef SYLE_BOOT_MANAGED_RUNTIME_HPP
#define SYLE_BOOT_MANAGED_RUNTIME_HPP

#include "managed_runtime.h"

namespace syle::boot {

uint64_t managed_hash(uint64_t h, const void *data, size_t len) noexcept;

bool managed_hash_vmcs_fields(uint64_t h, const uint32_t *fields, size_t count, void *ctx,
                              bool (*vmread)(void *ctx, uint32_t field, uint64_t *value), uint64_t &out) noexcept;

bool managed_clock_sample_ns(const lhcr_source &src, uint64_t &out) noexcept;

}  // namespace syle::boot

#endif /* SYLE_BOOT_MANAGED_RUNTIME_HPP */
