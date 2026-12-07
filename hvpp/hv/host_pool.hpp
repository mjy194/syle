#pragma once
#include "host_pool.h"

namespace syle {
    constexpr unsigned lane_owner(unsigned vcpu, unsigned lanes) noexcept { return vcpu % lanes; }
    firmware_host_pool &host_pool() noexcept;
    bool host_pool_control_intact(bool host_dirty, uint64_t cr0, uint64_t cr3, uint64_t cr4) noexcept;
    bool host_pool_planned_field(uint32_t encoding, uint64_t &out) noexcept;
    unsigned selected_vcpu() noexcept;
    uint32_t selected_lane() noexcept;
    uint8_t timer_shift() noexcept;
    void cr0_fixed(uint64_t &fixed0, uint64_t &fixed1) noexcept;
    void cr4_fixed(uint64_t &fixed0, uint64_t &fixed1) noexcept;
    bool tsc_uncertain_ok(unsigned owner, uint64_t limit) noexcept;
}
