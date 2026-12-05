#ifndef SYLE_HV_VMX_NESTED_RUNTIME_HPP
#define SYLE_HV_VMX_NESTED_RUNTIME_HPP

#include "vmx_nested_runtime.h"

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

#endif /* SYLE_HV_VMX_NESTED_RUNTIME_HPP */
