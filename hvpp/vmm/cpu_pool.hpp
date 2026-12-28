#pragma once

// 第 1 阶段过渡兼容头：syle::cpu_pool 别名转发至 vmm::sched。
#include "sched.hpp"

namespace syle {
    using cpu_pool = ::vmm::sched;
}  // namespace syle
