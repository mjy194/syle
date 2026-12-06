#ifndef SYLE_PCI_PT_POLICY_HPP
#define SYLE_PCI_PT_POLICY_HPP

#include "pci_pt_policy.h"

namespace syle {
    [[nodiscard]] constexpr bool pci_pt_is_nvme(uint32_t class_code) noexcept {
        return class_code == 0x010802u;
    }

    [[nodiscard]] constexpr bool pci_pt_is_xhci(uint32_t class_code) noexcept {
        return class_code == 0x0c0330u;
    }

    [[nodiscard]] constexpr unsigned pci_pt_scan_pass(uint32_t class_code, bool is_host_boot_controller) noexcept {
        return pci_pt_is_nvme(class_code) && !is_host_boot_controller ? 0u : 1u;
    }

    [[nodiscard]] syle_pci_pt_owner pci_pt_classify_device(const syle_pci_pt_candidate &cand,
                                                           unsigned assigned_count, unsigned max_devs,
                                                           unsigned irqs_used, unsigned max_irqs) noexcept;
    [[nodiscard]] const char *pci_pt_owner_reason(syle_pci_pt_owner owner) noexcept;
    [[nodiscard]] unsigned pci_pt_guest_slot(unsigned index) noexcept;
    [[nodiscard]] constexpr bool pci_pt_is_boot_bdf(bool has_boot, uint8_t boot_bus, uint8_t boot_dev,
                                                    uint8_t boot_fn, uint16_t bdf) noexcept {
        return has_boot && (bdf >> 8u) == boot_bus && ((bdf >> 3u) & 31u) == boot_dev && (bdf & 7u) == boot_fn;
    }
    void pci_pt_run_discovery_passes(const syle_pci_pt_inv_entry *entries, unsigned count,
                                     uint32_t skip_flags_mask,
                                     bool has_boot, uint8_t boot_bus, uint8_t boot_dev, uint8_t boot_fn,
                                     syle_pci_pt_discover_visit_fn visit, void *ctx) noexcept;
}
#endif
