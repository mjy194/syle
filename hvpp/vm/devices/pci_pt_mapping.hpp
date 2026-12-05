#ifndef SYLE_VM_DEVICES_PCI_PT_MAPPING_HPP
#define SYLE_VM_DEVICES_PCI_PT_MAPPING_HPP

#include "pci_pt_mapping.h"

namespace syle::vm_devices {

    [[nodiscard]] bool pci_pt_bar_range_valid(const syle_pci_pt_bar_view &bar,
                                              bool (*mmio64_valid)(uint64_t, uint64_t)) noexcept;
    [[nodiscard]] bool pci_pt_bars_overlap(const syle_pci_pt_bar_view &a,
                                          const syle_pci_pt_bar_view &b) noexcept;
    [[nodiscard]] bool pci_pt_bar_trapped(const syle_pci_pt_bar_view &bar, unsigned index, bool has_msix,
                                         uint32_t msix_table, uint32_t msix_pba, bool large_ept) noexcept;
    void pci_pt_msix_holes(unsigned index, bool has_msix, uint32_t msix_table, uint32_t msix_pba,
                           uint16_t msix_count, syle_pci_pt_mmio_hole (&out_holes)[2]) noexcept;
    [[nodiscard]] uint16_t pci_pt_host_command(uint16_t guest_cmd, bool all_bars_valid) noexcept;

}  // namespace syle::vm_devices
#endif /* SYLE_VM_DEVICES_PCI_PT_MAPPING_HPP */
