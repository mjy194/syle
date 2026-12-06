#ifndef SYLE_HV_PCI_PT_HW_H
#define SYLE_HV_PCI_PT_HW_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct syle_pci_pt_cfg_ops {
    uint32_t (*read32)(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off);
    void (*write32)(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t value);
    void (*write16)(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint16_t value);
};

/* The caller owns the config cycle and the device throughout the operation. */
uint8_t syle_pci_pt_find_cap(const struct syle_pci_pt_cfg_ops *ops, void *ctx,
                             uint8_t bus, uint8_t dev, uint8_t fn, uint8_t cap_id);
void syle_pci_pt_wake_to_d0(const struct syle_pci_pt_cfg_ops *ops, void *ctx,
                            uint8_t bus, uint8_t dev, uint8_t fn);
/* The caller must own the stopped device and supply its mapped BAR. */
bool syle_pci_pt_xhci_clean_reset(volatile uint8_t *base, uint32_t bar_size);

struct syle_pci_pt_msix_layout {
    uint32_t table_reg;
    uint32_t pba_reg;
    unsigned phys_count;
    unsigned irq_count;
};

/* Checks physical table/PBA bounds and overlap; failure preserves *out. */
bool syle_pci_pt_validate_msix(uint16_t msix_ctrl, uint32_t table_reg, uint32_t pba_reg,
                               const uint64_t bar_sizes[6], const bool bar_has_va[6],
                               unsigned max_msix, unsigned irqs_remaining, struct syle_pci_pt_msix_layout *out);

enum { SYLE_PCI_PT_NVME_OBS_COUNT = 10 };
struct syle_pci_pt_mmio_obs {
    bool is_nvme;
    uint64_t mmio_reads;
    uint64_t mmio_writes;
    uint64_t last_offset;
    uint64_t last_value;
    unsigned last_bar;
    unsigned last_width;
    bool last_write;
    uint32_t nvme_seen;
    uint32_t nvme_values[SYLE_PCI_PT_NVME_OBS_COUNT];
};

/* Observes a completed access without issuing any device reads. */
void syle_pci_pt_observe_mmio(struct syle_pci_pt_mmio_obs *obs, unsigned bar, uint64_t offset,
                             unsigned width, bool write, uint64_t value);
const uint32_t *syle_pci_pt_nvme_observed_offsets(unsigned *out_count);

/* Physical MSI/MSI-X masking, programming, and PCIe bus-master quiesce. */
void syle_pci_pt_hw_mask_interrupts(const struct syle_pci_pt_cfg_ops *ops, void *ctx,
                                    uint8_t bus, uint8_t dev, uint8_t fn,
                                    uint8_t msi_cap, uint8_t msix_cap);
void syle_pci_pt_hw_prepare_msix(volatile uint32_t *table, unsigned phys_msix_count);
void syle_pci_pt_hw_sync_interrupts(const struct syle_pci_pt_cfg_ops *ops, void *ctx,
                                    uint8_t bus, uint8_t dev, uint8_t fn,
                                    uint8_t msi_cap, bool msi_64bit,
                                    uint8_t msix_cap, unsigned phys_msix_count,
                                    volatile uint32_t *table,
                                    uint32_t host_bsp_apic_id, uint32_t host_vec_base,
                                    unsigned irq_count, uint64_t msix_unmasked_mask,
                                    uint16_t guest_msix_control, bool msi_active);
bool syle_pci_pt_hw_quiesce_device(const struct syle_pci_pt_cfg_ops *ops, void *ctx,
                                   uint8_t bus, uint8_t dev, uint8_t fn,
                                   uint8_t msi_cap, uint8_t msix_cap,
                                   unsigned max_polls);

#ifdef __cplusplus
}
#endif
#endif
