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
}
#endif
