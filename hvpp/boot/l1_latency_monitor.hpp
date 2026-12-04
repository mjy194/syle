#ifndef SYLE_BOOT_L1_LATENCY_MONITOR_HPP
#define SYLE_BOOT_L1_LATENCY_MONITOR_HPP

#include "l1_latency_monitor.h"

namespace syle::boot {

    void record_l1_latency_slot(l1_latency &t, bool entering, bool runnable, uint64_t now) noexcept;
    bool handle_l1_latency_cpuid(l1_latency &t, unsigned id, uint32_t leaf, uint32_t sub, bool handoff_ready,
                                 uint64_t sample_tsc, syle_l1_latency_cpuid_regs &out) noexcept;

}  // namespace syle::boot

#endif /* SYLE_BOOT_L1_LATENCY_MONITOR_HPP */
