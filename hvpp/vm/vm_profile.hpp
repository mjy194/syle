#ifndef SYLE_VM_PROFILE_HPP
#define SYLE_VM_PROFILE_HPP

#include "vm_profile.h"

struct syle_mach_profile;

namespace syle {

    struct vm_profile {
        syle_acpi_profile acpi_profile = SYLE_ACPI_PROFILE_MINIMAL;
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
            return {SYLE_ACPI_PROFILE_MINIMAL};
        }

        static constexpr vm_profile full_pc() noexcept {
            vm_profile p{SYLE_ACPI_PROFILE_FULL_PC};
            p.native_irq_policy = true;
            p.tsc_sync = true;
            return p;
        }

        static constexpr vm_profile from_c(const syle_vm_profile &c) noexcept {
            return {
                c.acpi_profile, c.cpu_count, c.host_parallel, c.runtime_smp, c.smp,
                c.nested, c.pci_passthrough, c.graphics, c.disk_writable, c.warm_restart,
                c.native_irq_policy, c.msr_bitmap, c.high_ram, c.tsc_sync, c.s5_menu,
                c.halt, c.observe_halt, c.debug_pf, c.park_for_peers,
            };
        }

        template <class MachProfile>
        static constexpr vm_profile from_mach(const MachProfile &m) noexcept {
            vm_profile p{};
            p.acpi_profile = m.full_pc_acpi ? SYLE_ACPI_PROFILE_FULL_PC : SYLE_ACPI_PROFILE_MINIMAL;
            p.host_parallel = m.host_parallel;
            p.runtime_smp = m.runtime_smp;
            p.smp = m.guest_smp;
            p.nested = m.nested_vmx;
            p.pci_passthrough = m.pci_passthrough;
            p.graphics = m.graphics;
            p.disk_writable = m.persistent;
            p.warm_restart = m.warm_restart;
            p.native_irq_policy = m.win_guest_policy;
            p.msr_bitmap = m.msr_bmp;
            p.high_ram = m.high_ram;
            p.tsc_sync = m.tsc_sync;
            p.s5_menu = m.s5_menu;
            return p;
        }

        constexpr syle_vm_profile to_c() const noexcept {
            return {
                acpi_profile, cpu_count, host_parallel, runtime_smp, smp,
                nested, pci_passthrough, graphics, disk_writable, warm_restart,
                native_irq_policy, msr_bitmap, high_ram, tsc_sync, s5_menu,
                halt, observe_halt, debug_pf, park_for_peers,
            };
        }
    };

}  // namespace syle

#endif /* SYLE_VM_PROFILE_HPP */
