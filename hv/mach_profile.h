#ifndef SYLE_MACH_PROFILE_H
#define SYLE_MACH_PROFILE_H
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
    struct syle_mach_profile {
            bool host_parallel, runtime_smp, guest_smp, nested_vmx;
            bool pci_passthrough, passthrough_default, graphics, persistent, full_pc_acpi;
            bool warm_restart, win_guest_policy;
            bool msr_bmp, high_ram, tsc_sync, s5_menu;
            bool boot_linux, mmio_de_config;
    };
    /* Immutable capabilities of this image; not the active guest's runtime state. */
    const struct syle_mach_profile *syle_mach_active_profile(void);
#ifdef __cplusplus
}
#endif
#endif
