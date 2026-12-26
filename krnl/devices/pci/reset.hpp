#pragma once

#include "config.hpp"

namespace krnl::pci {
    void wake_to_d0(const pci_cfg_ops &, uint8_t bus, uint8_t dev, uint8_t fn) noexcept;
    [[nodiscard]] bool quiesce_device(const pci_cfg_ops &, uint8_t bus, uint8_t dev, uint8_t fn,
                                      uint8_t msi_cap, uint8_t msix_cap, unsigned max_polls) noexcept;
    [[nodiscard]] bool xhci_clean_reset(volatile uint8_t *base, uint32_t bar_size) noexcept;
}  // namespace krnl::pci
