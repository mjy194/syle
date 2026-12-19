#ifndef SYLE_VM_PROFILE_HPP
#define SYLE_VM_PROFILE_HPP

#include <cstdint>

namespace syle {

    /* Explicit ACPI table profile (decouples VM configuration from Guest OS macros). */
    enum class acpi_profile : uint8_t {
        minimal = 0,
        full_pc = 1,
    };

    struct vm_profile {
        syle::acpi_profile acpi = syle::acpi_profile::minimal;
        uint32_t cpu_count{1};
        bool host_parallel{false};
        bool runtime_smp{false};
        bool smp{false};
        bool nested{false};
        bool pci_passthrough{false};
        bool graphics{false};
        bool disk_writable{false};
        bool warm_restart{false};
        bool native_irq_policy{false};
        bool msr_bitmap{false};
        bool high_ram{false};
        bool tsc_sync{false};
        bool s5_menu{false};
        bool halt{false};
        bool observe_halt{false};
        bool debug_pf{false};
        bool park_for_peers{false};

        static constexpr vm_profile minimal() noexcept {
            return {syle::acpi_profile::minimal};
        }

        static constexpr vm_profile full_pc() noexcept {
            vm_profile p{syle::acpi_profile::full_pc};
            p.native_irq_policy = true;
            p.tsc_sync = true;
            return p;
        }
    };

}  // namespace syle

#endif /* SYLE_VM_PROFILE_HPP */
