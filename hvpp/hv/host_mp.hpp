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
#ifdef SYLE_HOST_PARALLEL
    inline unsigned owner(unsigned vcpu_id) noexcept { return fmp_owner(vcpu_id); }
    inline bool switch_lane(unsigned vcpu_id, uint64_t from, uint64_t to, bool nested) noexcept {
        return fmp_switch_lane(vcpu_id, from, to, nested);
    }
    bool vmcs_batch(nested_vmcs_batch *batch, bool write) noexcept;
    bool invept(unsigned vcpu_id, uint64_t eptp) noexcept;
    bool reset_lane(unsigned vcpu_id, uint64_t stack_top, uint64_t fallback_rip) noexcept;
    lvs_result run_remote(lvs_state &state, const lvs_ops &ops,
                          lvs_result (*local_run)(unsigned, lvs_state *, const lvs_ops *),
                          void (*fatal)()) noexcept;
#endif
}  // namespace syle::hv_runtime
