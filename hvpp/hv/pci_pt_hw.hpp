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
    void mask_interrupts(const syle_pci_pt_cfg_ops &ops, void *ctx,
                         uint8_t bus, uint8_t dev, uint8_t fn,
                         uint8_t msi_cap, uint8_t msix_cap) noexcept;
    void prepare_msix(volatile uint32_t *table, unsigned phys_msix_count) noexcept;
    void sync_interrupts(const syle_pci_pt_cfg_ops &ops, void *ctx,
                         uint8_t bus, uint8_t dev, uint8_t fn,
                         uint8_t msi_cap, bool msi_64bit,
                         uint8_t msix_cap, unsigned phys_msix_count,
                         volatile uint32_t *table,
                         uint32_t host_bsp_apic_id, uint32_t host_vec_base,
                         unsigned irq_count, uint64_t msix_unmasked_mask,
                         uint16_t guest_msix_control, bool msi_active) noexcept;
    [[nodiscard]] bool quiesce_device(const syle_pci_pt_cfg_ops &ops, void *ctx,
                                      uint8_t bus, uint8_t dev, uint8_t fn,
                                      uint8_t msi_cap, uint8_t msix_cap,
                                      unsigned max_polls) noexcept;
    [[nodiscard]] bool probe_bars(const syle_pci_pt_cfg_ops &ops, void *ctx,
                                  uint8_t bus, uint8_t dev, uint8_t fn,
                                  syle_pci_pt_probed_bar (&out_bars)[6],
                                  syle_pci_pt_overlap_fn existing_overlap, void *overlap_ctx) noexcept;
    void save_cfg(const syle_pci_pt_cfg_ops &ops, void *ctx,
                  uint8_t bus, uint8_t dev, uint8_t fn,
                  uint8_t msi_cap, uint8_t msix_cap,
                  syle_pci_pt_saved_cfg &out) noexcept;
    void restore_cfg(const syle_pci_pt_cfg_ops &ops, void *ctx,
                     uint8_t bus, uint8_t dev, uint8_t fn,
                     const syle_pci_pt_saved_cfg &saved) noexcept;
    void format_device_status(const syle_pci_pt_status_snapshot &snap,
                              void (*log_text_fn)(const char *),
                              void (*log_hex_fn)(uint64_t)) noexcept;
}
#endif
