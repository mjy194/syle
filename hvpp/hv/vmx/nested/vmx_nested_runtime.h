#ifndef SYLE_HV_VMX_NESTED_RUNTIME_H
#define SYLE_HV_VMX_NESTED_RUNTIME_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C++" {
extern "C" {
#endif

#include "nested_vmx.h"

struct vmx_nested_rdtsc_io {
    void *ctx;
    bool (*rd)(void *ctx, uint32_t field, uint64_t *value);
    bool (*wr)(void *ctx, uint32_t field, uint64_t value);
    bool (*sample_tsc)(void *ctx, uint64_t *sample_tsc_out);
};

struct vmx_nested_rdtsc_result {
    uint64_t sample_tsc;
    uint64_t offset;
    uint64_t value;
    uint64_t cs;
};

struct vmx_nested_cache_io {
    void *ctx;
    bool (*ordering_barrier)(void *ctx);
    bool (*cache_maintain)(void *ctx, bool *attempted);
    bool (*wr)(void *ctx, uint32_t field, uint64_t value);
    bool (*reentry_event)(void *ctx);
};

/* Emulate an L2 RDTSC VM-exit using VMCS12 primary controls and TSC offset. */
bool vmx_nested_emulate_rdtsc(const struct nvmx *vmcs12, uint64_t tsc_origin, uint64_t gpr[15],
                              const struct vmx_nested_rdtsc_io *io, struct vmx_nested_rdtsc_result *out);

/* Compute L2 hardware TSC scaling sequence and effective VMCS02 offset. */
uint32_t vmx_nested_compute_tsc_sequence(const struct nvmx *vmcs12, uint32_t verified_sequence,
                                         bool sequence_valid, uint64_t vmx_multiplier, uint64_t vmx_offset,
                                         uint64_t tsc_origin, uint64_t host_primary_caps,
                                         uint64_t host_secondary_caps, uint64_t *offset_out);

/* Stage a fallback to trapped L2 RDTSC after an epoch change. The caller
 * supplies staging callbacks and publishes the staged state only after commit. */
bool vmx_nested_revalidate_tsc_scaling(uint32_t *entry_tsc_sequence, bool sequence_valid, const uint32_t *plan_fields,
                                       unsigned plan_count, uint64_t *cpu_fields, void *ctx,
                                       bool (*write_field)(void *ctx, uint32_t field, uint64_t value));

/* Decide whether an L2 WBINVD exit (reason 54) is intercepted by L1 secondary controls. */
int vmx_nested_cache_intercept(uint64_t reason, uint64_t sec_ctrl, bool primary_ok, uint64_t primary_ctrl);

/* Execute a two-phase L2 cache maintenance / ordering barrier + retirement transaction. */
bool vmx_nested_cache_complete(bool *cache_failed, bool *cache_busy, uint64_t next_rip, uint64_t flags,
                               uint64_t blocking, bool ordering_only, const struct vmx_nested_cache_io *io);

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
namespace syle::vmx {

    constexpr uint32_t kL2TscOffsetBit = 1u << 3;
    constexpr uint32_t kL2RdtscExitBit = 1u << 12;
    constexpr uint32_t kL2TscScaleBit = 1u << 25;

    bool nested_emulate_rdtsc(const nvmx &vmcs12, uint64_t tsc_origin, uint64_t gpr[15],
                              const vmx_nested_rdtsc_io &io, vmx_nested_rdtsc_result *out) noexcept;

    uint32_t nested_compute_tsc_sequence(const nvmx &vmcs12, uint32_t verified_sequence, bool sequence_valid,
                                         uint64_t vmx_multiplier, uint64_t vmx_offset, uint64_t tsc_origin,
                                         uint64_t host_primary_caps, uint64_t host_secondary_caps,
                                         uint64_t &offset_out) noexcept;

    bool nested_revalidate_tsc_scaling(uint32_t &entry_tsc_sequence, bool sequence_valid, const uint32_t *plan_fields,
                                       unsigned plan_count, uint64_t *cpu_fields, void *ctx,
                                       bool (*write_field)(void *ctx, uint32_t field, uint64_t value)) noexcept;

    int nested_cache_intercept(uint64_t reason, uint64_t sec_ctrl, bool primary_ok, uint64_t primary_ctrl) noexcept;

    bool nested_cache_complete(bool &cache_failed, bool &cache_busy, uint64_t next_rip, uint64_t flags,
                               uint64_t blocking, bool ordering_only, const vmx_nested_cache_io &io) noexcept;

}  // namespace syle::vmx
}
#endif /* __cplusplus */

#endif /* SYLE_HV_VMX_NESTED_RUNTIME_H */
