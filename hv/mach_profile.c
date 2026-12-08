#include "mach_profile.h"

const struct syle_mach_profile *syle_mach_active_profile(void) {
    static const struct syle_mach_profile profile = {
#ifdef SYLE_HOST_PARALLEL
        .host_parallel = true,
#else
        .host_parallel = false,
#endif
#ifdef SYLE_RUNTIME_SMP
        .runtime_smp = true,
#endif
#ifdef SYLE_GUEST_SMP
        .guest_smp = true,
#endif
#ifdef SYLE_NESTED_VMX
        .nested_vmx = true,
#endif
#ifdef SYLE_PCI_PASSTHROUGH
        .passthrough_default = true,
#endif
#ifdef SYLE_FIRMWARE_PERSISTENT
        .pci_passthrough = true,
        .persistent = true,
#endif
#ifdef SYLE_FIRMWARE_GRAPHICS
        .graphics = true,
#endif
#ifdef SYLE_FIRMWARE_BOOT_LINUX
        .boot_linux = true,
#endif
#ifdef SYLE_FMM_DE_CONFIG
        .mmio_de_config = true,
#endif
#ifdef SYLE_WINDOWS_GUEST
        .full_pc_acpi = true,
        .win_guest_policy = true,
        .tsc_sync = true,
#ifdef SYLE_WINDOWS_RAM_4G
        .high_ram = true,
#endif
#ifdef SYLE_HOST_PARALLEL
        .warm_restart = true,
        .msr_bmp = true,
        .s5_menu = true,
#endif
#endif
    };
    return &profile;
}
