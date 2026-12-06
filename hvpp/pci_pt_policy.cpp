#include "pci_pt_policy.hpp"

namespace syle {
    syle_pci_pt_owner pci_pt_classify_device(const syle_pci_pt_candidate &cand,
                                             unsigned assigned_count, unsigned max_devs,
                                             unsigned irqs_used, unsigned max_irqs) noexcept {
        const unsigned base_class = cand.class_code >> 16;
        if (cand.is_host_boot_controller)
            return SYLE_PCI_OWNER_HOST_STORAGE;
        if ((cand.header_type & 0x7fu) != 0 || base_class == 6)
            return SYLE_PCI_OWNER_HOST_BRIDGE;
        if (base_class == 3)
            return SYLE_PCI_OWNER_DISPLAY;
        if (base_class == 8 || base_class == 5 || base_class == 11)
            return SYLE_PCI_OWNER_HOST_PLATFORM;
        if (!cand.has_msi_or_msix)
            return SYLE_PCI_OWNER_NO_MSI;
        if (assigned_count >= max_devs || !pci_pt_guest_slot(assigned_count))
            return SYLE_PCI_OWNER_CAPACITY;
        if (irqs_used >= max_irqs)
            return SYLE_PCI_OWNER_IRQ_CAPACITY;
        if (!cand.dma_supported)
            return SYLE_PCI_OWNER_NO_DMA;
        return SYLE_PCI_OWNER_GUEST;
    }

    const char *pci_pt_owner_reason(syle_pci_pt_owner owner) noexcept {
        switch (owner) {
        case SYLE_PCI_OWNER_GUEST: return "guest";
        case SYLE_PCI_OWNER_HOST_STORAGE: return "host-storage";
        case SYLE_PCI_OWNER_HOST_BRIDGE: return "host-bridge";
        case SYLE_PCI_OWNER_DISPLAY: return "display-backend-required";
        case SYLE_PCI_OWNER_HOST_PLATFORM: return "host-platform";
        case SYLE_PCI_OWNER_NO_MSI: return "MSI-or-MSIX-required";
        case SYLE_PCI_OWNER_CAPACITY: return "capacity";
        case SYLE_PCI_OWNER_IRQ_CAPACITY: return "irq-capacity";
        case SYLE_PCI_OWNER_NO_DMA: return "DMA-domain-unavailable";
        }
        return "host-platform";
    }

    unsigned pci_pt_guest_slot(unsigned index) noexcept {
        constexpr unsigned slots[] = {4, 5, 6, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20};
        return index < sizeof(slots) / sizeof(slots[0]) ? slots[index] : 0;
    }

    void pci_pt_run_discovery_passes(const syle_pci_pt_inv_entry *entries, unsigned count,
                                     uint32_t skip_flags_mask,
                                     bool has_boot, uint8_t boot_bus, uint8_t boot_dev, uint8_t boot_fn,
                                     syle_pci_pt_discover_visit_fn visit, void *ctx) noexcept {
        if (!entries || !visit)
            return;
        for (unsigned pass = 0; pass < 2u; ++pass) {
            for (unsigned i = 0; i < count; ++i) {
                const auto &e = entries[i];
                if (e.flags & skip_flags_mask)
                    continue;
                const bool host_boot = pci_pt_is_boot_bdf(has_boot, boot_bus, boot_dev, boot_fn, e.bdf);
                if (pci_pt_scan_pass(e.class_revision >> 8u, host_boot) == pass)
                    visit(i, host_boot, ctx);
            }
        }
    }
}

extern "C" {
    bool syle_pci_pt_is_nvme(uint32_t class_code) {
        return syle::pci_pt_is_nvme(class_code);
    }

    bool syle_pci_pt_is_xhci(uint32_t class_code) {
        return syle::pci_pt_is_xhci(class_code);
    }

    unsigned syle_pci_pt_scan_pass(uint32_t class_code, bool is_host_boot_controller) {
        return syle::pci_pt_scan_pass(class_code, is_host_boot_controller);
    }

    syle_pci_pt_owner syle_pci_pt_classify_device(const syle_pci_pt_candidate *cand,
                                                 unsigned assigned_count, unsigned max_devs,
                                                 unsigned irqs_used, unsigned max_irqs) {
        return cand ? syle::pci_pt_classify_device(*cand, assigned_count, max_devs, irqs_used, max_irqs)
                    : SYLE_PCI_OWNER_HOST_PLATFORM;
    }

    const char *syle_pci_pt_owner_reason(syle_pci_pt_owner owner) {
        return syle::pci_pt_owner_reason(owner);
    }

    unsigned syle_pci_pt_guest_slot(unsigned index) {
        return syle::pci_pt_guest_slot(index);
    }

    bool syle_pci_pt_is_boot_bdf(bool has_boot, uint8_t boot_bus, uint8_t boot_dev, uint8_t boot_fn, uint16_t bdf) {
        return syle::pci_pt_is_boot_bdf(has_boot, boot_bus, boot_dev, boot_fn, bdf);
    }

    void syle_pci_pt_run_discovery_passes(const syle_pci_pt_inv_entry *entries, unsigned count,
                                          uint32_t skip_flags_mask,
                                          bool has_boot, uint8_t boot_bus, uint8_t boot_dev, uint8_t boot_fn,
                                          syle_pci_pt_discover_visit_fn visit, void *ctx) {
        syle::pci_pt_run_discovery_passes(entries, count, skip_flags_mask, has_boot, boot_bus, boot_dev, boot_fn, visit, ctx);
    }
}
