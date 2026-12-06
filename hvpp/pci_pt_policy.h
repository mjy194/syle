#ifndef SYLE_PCI_PT_POLICY_H
#define SYLE_PCI_PT_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum syle_pci_pt_owner {
    SYLE_PCI_OWNER_GUEST,
    SYLE_PCI_OWNER_HOST_STORAGE,
    SYLE_PCI_OWNER_HOST_BRIDGE,
    SYLE_PCI_OWNER_DISPLAY,
    SYLE_PCI_OWNER_HOST_PLATFORM,
    SYLE_PCI_OWNER_NO_MSI,
    SYLE_PCI_OWNER_CAPACITY,
    SYLE_PCI_OWNER_IRQ_CAPACITY,
    SYLE_PCI_OWNER_NO_DMA,
};

struct syle_pci_pt_candidate {
    uint8_t bus;
    uint8_t dev;
    uint8_t fn;
    uint8_t header_type;
    uint32_t class_code;
    bool is_host_boot_controller;
    bool has_msi_or_msix;
    bool dma_supported;
};

bool syle_pci_pt_is_nvme(uint32_t class_code);
bool syle_pci_pt_is_xhci(uint32_t class_code);
/* The priority pass does not admit devices or reserve resources. */
unsigned syle_pci_pt_scan_pass(uint32_t class_code, bool is_host_boot_controller);
enum syle_pci_pt_owner syle_pci_pt_classify_device(const struct syle_pci_pt_candidate *cand,
                                                   unsigned assigned_count, unsigned max_devs,
                                                   unsigned irqs_used, unsigned max_irqs);
const char *syle_pci_pt_owner_reason(enum syle_pci_pt_owner owner);
unsigned syle_pci_pt_guest_slot(unsigned index);

struct syle_pci_pt_inv_entry {
    uint16_t bdf;
    uint32_t class_revision;
    uint32_t flags;
};

typedef void (*syle_pci_pt_discover_visit_fn)(unsigned index, bool is_host_boot, void *ctx);

bool syle_pci_pt_is_boot_bdf(bool has_boot, uint8_t boot_bus, uint8_t boot_dev, uint8_t boot_fn, uint16_t bdf);
void syle_pci_pt_run_discovery_passes(const struct syle_pci_pt_inv_entry *entries, unsigned count,
                                      uint32_t skip_flags_mask,
                                      bool has_boot, uint8_t boot_bus, uint8_t boot_dev, uint8_t boot_fn,
                                      syle_pci_pt_discover_visit_fn visit, void *ctx);

#ifdef __cplusplus
}
#endif
#endif
