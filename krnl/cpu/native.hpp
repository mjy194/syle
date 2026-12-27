#pragma once
#include "../../include/krnl/cpu.hpp"

namespace krnl::cpu::native {
    void prepare_local_cpu() noexcept;
    [[noreturn]] void halt_cpu() noexcept;
    bool boot_delay(unsigned ticks) noexcept;
    apic local_apic(ap_ref) noexcept;
    void mark_offline(ap_ref) noexcept;
    bool prepare_ipi(const apic &) noexcept;
    bool acknowledge_ipi(const apic &) noexcept;
    void wait_ipi() noexcept;
}  // namespace krnl::cpu::native
