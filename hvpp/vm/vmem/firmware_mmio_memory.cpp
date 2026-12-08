#include "../../../hv/firmware_mmio_memory.h"
#include "../../../hv/firmware_cpu_mode.h"
#include "../../../hv/mach_profile.h"
#include "../../../hv/pci_mmio_window.h"

static_assert(UINT64_C(0x100000000) + FWM_HIGH_BYTES <= PCI_MMIO64_BASE, "PCI aperture overlaps RAM");

fmm_paging_policy fmm_profile_policy(bool startup_cache_state) {
    const auto *profile = syle_mach_active_profile();
    const bool extended = profile->win_guest_policy;
    const bool boot_linux = profile->boot_linux;
    const bool de_cfg = profile->mmio_de_config;
    const uint32_t phys_bits = profile->high_ram ? 36u : 32u;
    const uint64_t phys_page_mask = ((UINT64_C(1) << phys_bits) - 1) & ~UINT64_C(4095);
    const uint64_t cr4_extra = extended ? (FCM_FSGSBASE | FCM_OSXSAVE) : UINT64_C(0);
    const uint64_t cr4_pce = extended ? (UINT64_C(1) << 8) : UINT64_C(0);

    uint64_t cr4_allowed = UINT64_C(0x2660);
    if (boot_linux)
        cr4_allowed = UINT64_C(0x26f8) | cr4_pce | cr4_extra;
    else if (de_cfg)
        cr4_allowed = UINT64_C(0x2668);

    const uint64_t page_mask = extended ? phys_page_mask : UINT64_C(0xfffff000);
    /* Address bits above the guest MAXPHYADDR through bit 51 are reserved.
     * Bits 62:52 are ignored with protection keys disabled. */
    const uint64_t reserved =
        extended ? (UINT64_C(0x000ffffffffff000) & ~phys_page_mask) : UINT64_C(0x7fffffff00000000);

    x86_paging_mode_policy policy{};
    policy.cr4_allowed = cr4_allowed;
    policy.page_mask = page_mask;
    policy.cr0_optional = (extended || startup_cache_state) ? UINT64_C(0x60000000) : UINT64_C(0);
    policy.efer_optional = extended ? 0x801u : (boot_linux ? 1u : 0u);
    policy.code =
        boot_linux ? (extended ? X86_PAGING_FLAT64_USER32 : X86_PAGING_FLAT64) : X86_PAGING_KERNEL64;
    return fmm_paging_policy{policy, reserved};
}

extern "C" bool fmm_profile_allow_mmio64(void) { return syle_mach_active_profile()->win_guest_policy; }
