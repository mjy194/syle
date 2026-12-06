#ifndef SYLE_VM_DEVICES_PCI_PT_MAPPING_HPP
#define SYLE_VM_DEVICES_PCI_PT_MAPPING_HPP

#include "pci_pt_mapping.h"

namespace syle::vm_devices {

    [[nodiscard]] uint32_t pci_pt_vcfg_read_dword(const syle_pci_pt_vcfg_view &view, unsigned reg, void *ctx,
                                                  syle_pci_pt_cfg_read_fn read_phys_dword,
                                                  syle_pci_pt_cfg_read_fn read_bar_dword) noexcept;
    [[nodiscard]] bool pci_pt_cfg_access_valid(unsigned off, unsigned width) noexcept;
    void pci_pt_cfg_apply_read(uint32_t current, unsigned off, unsigned width, uint64_t &rax) noexcept;
    [[nodiscard]] uint32_t pci_pt_cfg_merge_write(uint32_t current, unsigned off, unsigned width,
                                                  uint64_t rax) noexcept;

    [[nodiscard]] bool pci_pt_bar_range_valid(const syle_pci_pt_bar_view &bar,
                                              bool (*mmio64_valid)(uint64_t, uint64_t)) noexcept;
    [[nodiscard]] bool pci_pt_bars_overlap(const syle_pci_pt_bar_view &a,
                                          const syle_pci_pt_bar_view &b) noexcept;
    [[nodiscard]] bool pci_pt_bar_trapped(const syle_pci_pt_bar_view &bar, unsigned index, bool has_msix,
                                         uint32_t msix_table, uint32_t msix_pba, bool large_ept) noexcept;
    void pci_pt_msix_holes(unsigned index, bool has_msix, uint32_t msix_table, uint32_t msix_pba,
                           uint16_t msix_count, syle_pci_pt_mmio_hole (&out_holes)[2]) noexcept;
    [[nodiscard]] uint16_t pci_pt_host_command(uint16_t guest_cmd, bool all_bars_valid) noexcept;

    [[nodiscard]] bool pci_pt_msix_entry_unmasked(const syle_pci_pt_irq_state &state, unsigned index) noexcept;
    [[nodiscard]] uint64_t pci_pt_msix_unmasked_mask(const syle_pci_pt_irq_state &state) noexcept;
    [[nodiscard]] bool pci_pt_msi_active(const syle_pci_pt_irq_state &state) noexcept;
    [[nodiscard]] bool pci_pt_vcfg_write_irq(syle_pci_pt_irq_state &state, unsigned reg, uint32_t val,
                                             bool &clear_host_pending) noexcept;
    [[nodiscard]] bool pci_pt_msix_mmio_access(syle_pci_pt_irq_state &state, unsigned bar, uint64_t offset,
                                               unsigned width, bool write, uint64_t &value,
                                               void *pba_ctx, syle_pci_pt_read_pba_fn read_hw_pba,
                                               uint64_t host_irq_bits, bool &handled, bool &sync_needed) noexcept;
    [[nodiscard]] bool pci_pt_take_pending_irq(syle_pci_pt_irq_state &state, uint64_t newly_latched_bits,
                                               uint8_t *guest_vec, uint8_t *guest_dest) noexcept;

}  // namespace syle::vm_devices
#endif /* SYLE_VM_DEVICES_PCI_PT_MAPPING_HPP */
