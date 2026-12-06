#pragma once
#include "host_mp.h"

namespace syle::hv_runtime {
    bool run_group(syle_hmp_job *, unsigned, const syle_hmp_group_ops &) noexcept;

    // Native root resource transitions; guest teardown admission stays outside HV.
    int host_cpus(bool acquire, const sg_memory_ops &, lvn_context &, bool host_dirty, void (*fatal)()) noexcept;
}  // namespace syle::hv_runtime
