#ifndef SYLE_VM_PROFILE_HPP
#define SYLE_VM_PROFILE_HPP

#include "vm_profile.h"

namespace syle {

    struct vm_profile {
        syle_acpi_profile acpi_profile = SYLE_ACPI_PROFILE_MINIMAL;

        static constexpr vm_profile minimal() noexcept {
            return {SYLE_ACPI_PROFILE_MINIMAL};
        }

        static constexpr vm_profile full_pc() noexcept {
            return {SYLE_ACPI_PROFILE_FULL_PC};
        }

        constexpr syle_vm_profile to_c() const noexcept {
            return {acpi_profile};
        }
    };

}  // namespace syle

#endif /* SYLE_VM_PROFILE_HPP */
