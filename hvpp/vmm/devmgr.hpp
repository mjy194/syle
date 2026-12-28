#ifndef SYLE_VMM_DEVMGR_HPP
#define SYLE_VMM_DEVMGR_HPP

// 第 1 阶段过渡兼容头：syle::devmgr 及关联类型别名转发至 vmm::admit。
#include "admit.hpp"
#include "memmgr.hpp"

namespace syle {
    using dev_desc = ::vmm::dev_desc;
    using pt_grant = ::vmm::pt_grant;
    using dev_backend_ops = ::vmm::dev_backend_ops;
    using devmgr = ::vmm::admit;
}  // namespace syle

#endif /* SYLE_VMM_DEVMGR_HPP */
