#ifndef SYLE_VM_PROFILE_H
#define SYLE_VM_PROFILE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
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
#endif /* SYLE_VM_PROFILE_H */
