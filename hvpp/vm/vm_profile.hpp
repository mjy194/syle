#ifndef SYLE_VM_PROFILE_HPP
#define SYLE_VM_PROFILE_HPP

#include "vm_profile.h"

namespace syle {

    struct vm_profile {
        syle_acpi_profile acpi_profile = SYLE_ACPI_PROFILE_MINIMAL;
        bool hpet_irq_routing = false;
        bool io_latency_telemetry = true;
        bool dr6_single_step = true;

        static constexpr vm_profile minimal() noexcept {
            return {SYLE_ACPI_PROFILE_MINIMAL, false, true, true};
        }

        static constexpr vm_profile full_pc() noexcept {
            return {SYLE_ACPI_PROFILE_FULL_PC, true, true, true};
        }

        constexpr syle_vm_profile to_c() const noexcept {
            return {acpi_profile, hpet_irq_routing, io_latency_telemetry, dr6_single_step};
        }
    };

}  // namespace syle

#endif /* SYLE_VM_PROFILE_HPP */
