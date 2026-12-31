#ifndef SYLE_VM_DEVICES_PCI_PT_MAPPING_H
#define SYLE_VM_DEVICES_PCI_PT_MAPPING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C++" {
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

        struct syle_pci_pt_msix_entry {
                uint32_t address_lo;
                uint32_t address_hi;
                uint32_t data;
                uint32_t control;
        };

        struct syle_pci_pt_irq_state {
                bool has_msi;
                bool has_msix;
                bool guest_msi_en;
                uint16_t guest_msi_data;
                uint16_t guest_msix_control;
                uint32_t guest_msi_addr_lo;
                uint32_t guest_msi_addr_hi;
                uint32_t msix_table;
                uint32_t msix_pba;
                unsigned phys_msix_count;
                unsigned irq_count;
                uint64_t pending;
                struct syle_pci_pt_msix_entry *msix;
                /* Optional platform LAPIC base (0 selects default plat_conf::lapic_base). */
                uint32_t lapic_base;
        };

        typedef uint64_t (*syle_pci_pt_read_pba_fn)(void *ctx, unsigned bar, uint64_t pba_offset);

        bool syle_pci_pt_msix_entry_unmasked(const struct syle_pci_pt_irq_state *state, unsigned index);
        uint64_t syle_pci_pt_msix_unmasked_mask(const struct syle_pci_pt_irq_state *state);
        bool syle_pci_pt_msi_active(const struct syle_pci_pt_irq_state *state);
        bool syle_pci_pt_vcfg_write_irq(struct syle_pci_pt_irq_state *state, unsigned reg, uint32_t val,
                                        bool *clear_host_pending);
        bool syle_pci_pt_msix_mmio_access(struct syle_pci_pt_irq_state *state, unsigned bar, uint64_t offset,
                                          unsigned width, bool write, uint64_t *value, void *pba_ctx,
                                          syle_pci_pt_read_pba_fn read_hw_pba, uint64_t host_irq_bits, bool *handled,
                                          bool *sync_needed);
        bool syle_pci_pt_take_pending_irq(struct syle_pci_pt_irq_state *state, uint64_t newly_latched_bits,
                                          uint8_t *guest_vec, uint8_t *guest_dest);

#ifdef __cplusplus
    }
#endif

#ifdef __cplusplus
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
        [[nodiscard]] bool pci_pt_bars_overlap(const syle_pci_pt_bar_view &a, const syle_pci_pt_bar_view &b) noexcept;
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
                                                   unsigned width, bool write, uint64_t &value, void *pba_ctx,
                                                   syle_pci_pt_read_pba_fn read_hw_pba, uint64_t host_irq_bits,
                                                   bool &handled, bool &sync_needed) noexcept;
        [[nodiscard]] bool pci_pt_take_pending_irq(syle_pci_pt_irq_state &state, uint64_t newly_latched_bits,
                                                   uint8_t *guest_vec, uint8_t *guest_dest) noexcept;

    }  // namespace syle::vm_devices
}
#endif /* __cplusplus */

#endif /* SYLE_VM_DEVICES_PCI_PT_MAPPING_H */
