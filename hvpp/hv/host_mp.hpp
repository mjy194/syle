#pragma once
#include "host_mp.h"

namespace syle::hv_runtime {
    bool run_group(syle_hmp_job *, unsigned, const syle_hmp_group_ops &) noexcept;

    uint64_t lane_uncertainty(unsigned lane) noexcept;
    void record_lane_overlap(unsigned lane, uint64_t ticks, bool nested) noexcept;
    void record_group_overlap(bool nested) noexcept;

    bool invalidate_root(uint64_t root) noexcept;
    bool read_lane(unsigned lane, uint32_t field, uint64_t &value) noexcept;
    bool write_lane(unsigned lane, uint32_t field, uint64_t value) noexcept;

    // Native root resource transitions; guest teardown admission stays outside HV.
    int host_cpus(bool acquire, const sg_memory_ops &, lvn_context &, bool host_dirty, void (*fatal)()) noexcept;
}  // namespace syle::hv_runtime
