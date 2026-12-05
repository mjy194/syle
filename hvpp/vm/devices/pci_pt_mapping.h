#ifndef SYLE_VM_DEVICES_PCI_PT_MAPPING_H
#define SYLE_VM_DEVICES_PCI_PT_MAPPING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct syle_pci_pt_bar_view {
    uint64_t host;
    uint64_t size;
    uint64_t guest;
    bool io;
    bool wide;
    bool high;
};

struct syle_pci_pt_mmio_hole {
    uint64_t offset;
    size_t size;
};

/* The callback validates the platform's high MMIO aperture. */
bool syle_pci_pt_bar_range_valid(const struct syle_pci_pt_bar_view *bar,
                                bool (*mmio64_valid)(uint64_t base, uint64_t size));
/* Compare distinct, assigned BAR views in the same address space. */
bool syle_pci_pt_bars_overlap(const struct syle_pci_pt_bar_view *a, const struct syle_pci_pt_bar_view *b);
bool syle_pci_pt_bar_trapped(const struct syle_pci_pt_bar_view *bar, unsigned index, bool has_msix,
                            uint32_t msix_table, uint32_t msix_pba, bool large_ept);
void syle_pci_pt_msix_holes(unsigned index, bool has_msix, uint32_t msix_table, uint32_t msix_pba,
                           uint16_t msix_count, struct syle_pci_pt_mmio_hole out_holes[2]);
uint16_t syle_pci_pt_host_command(uint16_t guest_cmd, bool all_bars_valid);

#ifdef __cplusplus
}
#endif
#endif /* SYLE_VM_DEVICES_PCI_PT_MAPPING_H */
