#pragma once
#include "host_pool_resources.h"

namespace syle {
    int host_pool_acquire_cpus(syle_host_pool_state &, const syle_host_pool_ops &, unsigned cpu_count) noexcept;
    int host_pool_release_cpus(syle_host_pool_state &, const syle_host_pool_ops &, unsigned cpu_count) noexcept;
}
