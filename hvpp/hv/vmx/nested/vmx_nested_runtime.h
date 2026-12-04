#ifndef SYLE_HV_VMX_NESTED_RUNTIME_H
#define SYLE_HV_VMX_NESTED_RUNTIME_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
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

#ifdef __cplusplus
}
#endif
#endif /* SYLE_HV_VMX_NESTED_RUNTIME_H */
