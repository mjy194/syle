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

enum {
    SYLE_PCI_PT_VMSI_CAP = 0x80u,
    SYLE_PCI_PT_VMSIX_CAP = 0x90u,
};

struct syle_pci_pt_vcfg_view {
    uint16_t guest_cmd;
    uint8_t guest_int_line;
    bool has_msi;
    bool has_msix;
    bool guest_msi_en;
    uint32_t guest_msi_addr_lo;
    uint32_t guest_msi_addr_hi;
    uint16_t guest_msi_data;
    unsigned irq_count;
    uint16_t guest_msix_control;
    uint32_t msix_table;
    uint32_t msix_pba;
};

typedef uint32_t (*syle_pci_pt_cfg_read_fn)(void *ctx, unsigned index_or_reg);

/* Callbacks receive an aligned physical register offset or a BAR index, respectively.
 * A null view represents an absent device; missing callbacks return zero for their registers. */
uint32_t syle_pci_pt_vcfg_read_dword(const struct syle_pci_pt_vcfg_view *view, unsigned reg, void *ctx,
                                    syle_pci_pt_cfg_read_fn read_phys_dword,
                                    syle_pci_pt_cfg_read_fn read_bar_dword);
bool syle_pci_pt_cfg_access_valid(unsigned off, unsigned width);
/* Invalid accesses leave the destination/current dword unchanged. */
void syle_pci_pt_cfg_apply_read(uint32_t current, unsigned off, unsigned width, uint64_t *rax);
uint32_t syle_pci_pt_cfg_merge_write(uint32_t current, unsigned off, unsigned width, uint64_t rax);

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
