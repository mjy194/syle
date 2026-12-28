#ifndef SYLE_VMM_MEMMGR_HPP
#define SYLE_VMM_MEMMGR_HPP

// 第 1 阶段过渡兼容头：syle::memmgr 及关联类型别名转发至 vmm::quota。
#include "quota.hpp"

namespace syle {
    using free_rc = ::vmm::free_rc;
    using mem_grant = ::vmm::mem_grant;
    using q_stats = ::vmm::q_stats;
    using mem_backend_ops = ::vmm::mem_backend_ops;
    using memmgr = ::vmm::quota;
}  // namespace syle

#endif /* SYLE_VMM_MEMMGR_HPP */
