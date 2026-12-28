#ifndef SYLE_CORE_VMM_HPP
#define SYLE_CORE_VMM_HPP

// 第 1 阶段过渡兼容头：主实现收敛至 vmm::mgr（hvpp/vmm/mgr.hpp），
// 同时在 syle 命名空间保留类型与注册函数别名以平滑兼容 hvpp/mach/ 及既有测试。
#include "vmm/devmgr.hpp"
#include "vmm/memmgr.hpp"
#include "vmm/mgr.hpp"

namespace syle {
    using vmm = ::vmm::mgr;
    using width_admission = ::vmm::width_admission;
    using memory_binding_hooks = ::vmm::memory_binding_hooks;
    using management_step = ::vmm::management_step;
    using pool_executor = ::vmm::pool_executor;
    using round_executor = ::vmm::round_executor;

    using ::vmm::register_machine;
    using ::vmm::register_pool_executor;
    using ::vmm::register_round_executor;
    using ::vmm::register_secondary;
    using ::vmm::register_tertiary;
}  // namespace syle

#endif
