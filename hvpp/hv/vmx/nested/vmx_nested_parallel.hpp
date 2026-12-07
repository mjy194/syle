#ifndef SYLE_HV_VMX_NESTED_PARALLEL_HPP
#define SYLE_HV_VMX_NESTED_PARALLEL_HPP

#include "vmx_nested_parallel.h"
#include "../../host_mp.hpp"

namespace syle::vmx {

    [[nodiscard]] lvs_result run_parallel_l2_group(const vmx_nested_parallel_io &io, const syle_hmp_group_ops &group) noexcept;
    [[nodiscard]] lvs_result run_fixed_l2_group(const vmx_nested_fixed_group_io &io) noexcept;

}  // namespace syle::vmx
#endif /* SYLE_HV_VMX_NESTED_PARALLEL_HPP */
