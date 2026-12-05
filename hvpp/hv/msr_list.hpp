#pragma once
#include "msr_list.h"

namespace syle {
    bool msr_list_info(const syle_msr_list &, uint64_t &guest_pa, uint64_t &host_pa) noexcept;
    bool msr_list_bind(syle_msr_list &, const syle_msr_list_ops &) noexcept;
}
