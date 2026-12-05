#ifndef SYLE_VM_RUNTIME_PARALLEL_HPP
#define SYLE_VM_RUNTIME_PARALLEL_HPP
#include "runtime_parallel.h"
namespace syle::vm_runtime {
bool rp_open_lanes(const syle_rp_lane_ops &ops) noexcept;
bool rp_release_vcpus(const syle_rp_release_ops &ops) noexcept;
bool rp_runtime_group(const syle_rp_group_ops &ops, lvs_result *bsp_outcome) noexcept;
}
#endif
