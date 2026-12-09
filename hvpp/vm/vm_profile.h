#ifndef SYLE_VM_PROFILE_H
#define SYLE_VM_PROFILE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C++" {
extern "C" {
#endif

/* Explicit ACPI table profile served over fw_cfg (decouples VM devices from Guest OS macros). */
enum syle_acpi_profile {
    SYLE_ACPI_PROFILE_MINIMAL = 0,
    SYLE_ACPI_PROFILE_FULL_PC = 1,
};

struct syle_vm_profile {
    enum syle_acpi_profile acpi_profile;
#ifdef __cplusplus
    uint32_t cpu_count{};
    bool host_parallel{};
    bool runtime_smp{};
    bool smp{};
    bool nested{};
    bool pci_passthrough{};
    bool graphics{};
    bool disk_writable{};
    bool warm_restart{};
    bool native_irq_policy{};
    bool msr_bitmap{};
    bool high_ram{};
    bool tsc_sync{};
    bool s5_menu{};
    bool halt{};
    bool observe_halt{};
    bool debug_pf{};
    bool park_for_peers{};
#else
    uint32_t cpu_count;
    bool host_parallel;
    bool runtime_smp;
    bool smp;
    bool nested;
    bool pci_passthrough;
    bool graphics;
    bool disk_writable;
    bool warm_restart;
    bool native_irq_policy;
    bool msr_bitmap;
    bool high_ram;
    bool tsc_sync;
    bool s5_menu;
    bool halt;
    bool observe_halt;
    bool debug_pf;
    bool park_for_peers;
#endif
};

#define SYLE_VM_PROFILE_INIT_FROM_MACH(m, vcpus, nested_on) \
    {                                                       \
        (m)->full_pc_acpi ? SYLE_ACPI_PROFILE_FULL_PC : SYLE_ACPI_PROFILE_MINIMAL, \
        (vcpus),                                            \
        (m)->host_parallel,                                 \
        (m)->runtime_smp,                                   \
        (m)->guest_smp,                                     \
        (nested_on) && (m)->nested_vmx,                     \
        (m)->pci_passthrough,                               \
        (m)->graphics,                                      \
        (m)->persistent,                                    \
        (m)->warm_restart,                                  \
        (m)->win_guest_policy,                              \
        (m)->msr_bmp,                                       \
        (m)->high_ram,                                      \
        (m)->tsc_sync,                                      \
        (m)->s5_menu,                                       \
        false,                                              \
        false,                                              \
        false,                                              \
        false                                               \
    }

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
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
}
#endif /* __cplusplus */

#endif /* SYLE_VM_PROFILE_H */
