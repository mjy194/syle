#ifndef SYLE_CORE_VMM_HPP
#define SYLE_CORE_VMM_HPP

// 统一 VMM 控制面门面头文件：主实现位于 vmm::mgr（hvpp/vmm/mgr.hpp），
// 在 syle 命名空间保留必要类型与注册函数别名以兼容 hvpp/mach/ 及既有测试。
#include "vmm/assembly.hpp"
#include "vmm/mgr.hpp"

namespace syle {
    using vmm = ::vmm::mgr;
    using vm_slot = ::vmm::mgr::slot;
    using assembly_cfg = ::vmm::assembly_cfg;
    using assembly_receipt = ::vmm::assembly_receipt;
    using vm_assembly = ::vmm::vm_assembly;
    using free_rc = ::vmm::free_rc;
    using mem_grant = ::vmm::mem_grant;
    using q_stats = ::vmm::q_stats;
    using mem_backend_ops = ::vmm::mem_backend_ops;
    using dev_desc = ::vmm::dev_desc;
    using pt_grant = ::vmm::pt_grant;
    using dev_backend_ops = ::vmm::dev_backend_ops;
    using width_admission = ::vmm::width_admission;
    using memory_binding_hooks = ::vmm::memory_binding_hooks;
    using management_step = ::vmm::management_step;
    using pool_executor = ::vmm::pool_executor;
    using round_executor = ::vmm::round_executor;

    using ::vmm::management;
    using ::vmm::register_machine;
    using ::vmm::register_pool_executor;
    using ::vmm::register_round_executor;
    using ::vmm::register_secondary;
    using ::vmm::register_tertiary;
}  // namespace syle

#endif
