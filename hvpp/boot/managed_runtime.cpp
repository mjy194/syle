#include "managed_runtime.hpp"

namespace syle::boot {

uint64_t managed_hash(uint64_t h, const void *data, size_t len) noexcept {
    if (!data && len) {
        return h;
    }
    const auto *b = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= b[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

bool managed_hash_vmcs_fields(uint64_t h, const uint32_t *fields, size_t count, void *ctx,
                              bool (*vmread)(void *ctx, uint32_t field, uint64_t *value), uint64_t &out) noexcept {
    if ((!fields && count) || !vmread) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        uint64_t v = 0;
        if (!vmread(ctx, fields[i], &v)) {
            return false;
        }
        h = managed_hash(h, &v, sizeof v);
    }
    out = h;
    return true;
}

bool managed_clock_sample_ns(const lhcr_source &src, uint64_t &out) noexcept {
    lhc_sample sample{};
    if (!src.sample || !src.properties.verified || !src.properties.invariant || src.properties.hz < 1000000u ||
        src.properties.hz > UINT64_C(10000000000) || !src.sample(src.ctx, &sample) ||
        sample.epoch != src.properties.epoch || sample.cpu != src.properties.cpu) {
        return false;
    }
    const uint64_t seconds = sample.tsc / src.properties.hz;
    const uint64_t fraction = (sample.tsc % src.properties.hz) * UINT64_C(1000000000) / src.properties.hz;
    if (seconds > (UINT64_MAX - fraction) / UINT64_C(1000000000)) {
        return false;
    }
    out = seconds * UINT64_C(1000000000) + fraction;
    return true;
}

}  // namespace syle::boot

extern "C" {

uint64_t syle_managed_hash(uint64_t h, const void *data, size_t len) {
    return syle::boot::managed_hash(h, data, len);
}

bool syle_managed_hash_vmcs_fields(uint64_t h, const uint32_t *fields, size_t count, void *ctx,
                                   bool (*vmread)(void *, uint32_t, uint64_t *), uint64_t *out) {
    return out && syle::boot::managed_hash_vmcs_fields(h, fields, count, ctx, vmread, *out);
}

bool syle_managed_clock_sample_ns(const struct lhcr_source *src, uint64_t *out) {
    return src && out && syle::boot::managed_clock_sample_ns(*src, *out);
}

}  // extern "C"
