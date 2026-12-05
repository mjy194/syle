#ifndef SYLE_HV_PCI_PT_HW_HPP
#define SYLE_HV_PCI_PT_HW_HPP

#include "pci_pt_hw.h"

namespace syle::pci_pt_hw {
    [[nodiscard]] uint8_t find_cap(const syle_pci_pt_cfg_ops &ops, void *ctx,
                                   uint8_t bus, uint8_t dev, uint8_t fn, uint8_t cap_id) noexcept;
    void wake_to_d0(const syle_pci_pt_cfg_ops &ops, void *ctx, uint8_t bus, uint8_t dev, uint8_t fn) noexcept;
    [[nodiscard]] bool xhci_clean_reset(volatile uint8_t *base, uint32_t bar_size) noexcept;
    [[nodiscard]] bool validate_msix(uint16_t msix_ctrl, uint32_t table_reg, uint32_t pba_reg,
                                     const uint64_t bar_sizes[6], const bool bar_has_va[6], unsigned max_msix,
                                     unsigned irqs_remaining, syle_pci_pt_msix_layout &out) noexcept;
    void observe_mmio(syle_pci_pt_mmio_obs &obs, unsigned bar, uint64_t offset, unsigned width, bool write,
                      uint64_t value) noexcept;
    [[nodiscard]] const uint32_t *nvme_observed_offsets(unsigned *out_count) noexcept;
}
#endif
