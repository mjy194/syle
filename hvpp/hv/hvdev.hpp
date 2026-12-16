#ifndef SYLE_HV_HVDEV_HPP
#define SYLE_HV_HVDEV_HPP

#include <cstddef>

#include <hv/hv_types.hpp>

namespace syle {

    /* Physical PCI passthrough hardware primitive wrapper (for vmm::devmgr / mach).
     * Consolidates pci_pt_hw config/BAR/quiesce/MSI-X primitives and IOMMU binding. */
    class hvdev final {
        public:
            static constexpr size_t kMaxDmaMappings = 16;
            static constexpr size_t kNvmeObsCount = 10;

            using overlap_fn = bool (*)(void *ctx, bool io, uint64_t host, uint64_t size) noexcept;

            struct saved_cfg {
                    uint16_t command{};
                    uint16_t msi_ctl{};
                    uint16_t msix_ctl{};
                    uint16_t pm_csr{};
                    uint32_t msi_addr_lo{};
                    uint32_t msi_addr_hi{};
                    uint16_t msi_data{};
                    uint32_t msi_mask{};
                    uint8_t msi_cap{};
                    uint8_t msix_cap{};
                    uint8_t pm_cap{};
            };

            struct probed_bar {
                    uint64_t host{};
                    uint64_t size{};
                    uint32_t flags{};
                    bool io{};
                    bool wide{};
                    bool high{};
            };

            struct msix_layout {
                    uint32_t table_reg{};
                    uint32_t pba_reg{};
                    unsigned phys_count{};
                    unsigned irq_count{};
            };

            struct mmio_obs {
                    bool is_nvme;
                    uint64_t mmio_reads;
                    uint64_t mmio_writes;
                    uint64_t last_offset;
                    uint64_t last_value;
                    unsigned last_bar;
                    unsigned last_width;
                    bool last_write;
                    uint32_t nvme_seen;
                    uint32_t nvme_values[kNvmeObsCount];
            };

            struct status_snapshot {
                    unsigned slot{};
                    uint16_t bdf{};
                    unsigned irq_count{};
                    uint16_t guest_cmd{};
                    uint16_t host_command{};
                    bool guest_msi_en{};
                    uint16_t guest_msix_control{};
                    uint64_t msix_valid_unmasked{};
                    uint64_t host_received{};
                    uint64_t pending{};
                    uint64_t delivered_irqs{};
                    uint64_t native_bar_mask{};
                    const mmio_obs *obs{};
            };

            constexpr hvdev() noexcept = default;
            ~hvdev() noexcept {
                if (_dma_count != 0)
                    __builtin_trap();
            }
            hvdev(const hvdev &) = delete;
            hvdev &operator=(const hvdev &) = delete;

            /* Bind BDF + config ops and discover MSI/MSI-X caps without probing BARs yet. */
            [[nodiscard]] hv_status attach(pci_bdf bdf, const pci_cfg_ops &cfg) noexcept;
            [[nodiscard]] hv_status attach(pci_bdf bdf, const pci_cfg_ops &cfg, uint8_t msi_cap, uint8_t msix_cap) noexcept;
            [[nodiscard]] hv_status probe(pci_bdf bdf, const pci_cfg_ops &cfg) noexcept;
            [[nodiscard]] hv_status probe_bars(probed_bar (&out_bars)[6], overlap_fn existing_overlap = nullptr,
                                               void *overlap_ctx = nullptr) noexcept;

            [[nodiscard]] uint8_t find_cap(uint8_t cap_id) const noexcept;
            void save_cfg(saved_cfg &out) const noexcept;
            void restore_cfg(const saved_cfg &saved) const noexcept;
            void wake_to_d0() const noexcept;
            void mask_interrupts() const noexcept;
            void sync_interrupts(bool msi_64bit, unsigned phys_msix_count, volatile uint32_t *table,
                                 uint32_t host_bsp_apic_id, uint32_t host_vec_base, unsigned irq_count,
                                 uint64_t msix_unmasked_mask, uint16_t guest_msix_control,
                                 bool msi_active) const noexcept;
            [[nodiscard]] hv_status quiesce(unsigned max_polls = 1000u) noexcept;
            [[nodiscard]] hv_status quiesce_and_reset(unsigned max_polls = 1000u) noexcept;

            [[nodiscard]] hv_status bind_iommu(const iommu_ops &iommu, uint64_t gpa, uint64_t hpa, uint64_t size,
                                               unsigned perms) noexcept;
            [[nodiscard]] hv_status unbind_iommu(uint64_t gpa, uint64_t size) noexcept;

            [[nodiscard]] hv_status read_bar(uint8_t index, pci_bar_info &out) const noexcept;
            [[nodiscard]] hv_status configure_msix(volatile uint32_t *table, uint16_t entry, uint64_t addr,
                                                   uint32_t data, bool masked) noexcept;

            [[nodiscard]] static bool validate_msix(uint16_t msix_ctrl, uint32_t table_reg, uint32_t pba_reg,
                                                    const uint64_t bar_sizes[6], const bool bar_has_va[6],
                                                    unsigned max_msix, unsigned irqs_remaining,
                                                    msix_layout &out) noexcept;
            static void prepare_msix(volatile uint32_t *table, unsigned phys_msix_count) noexcept;
            [[nodiscard]] static bool xhci_clean_reset(volatile uint8_t *base, uint32_t bar_size) noexcept;
            static void observe_mmio(mmio_obs &obs, unsigned bar, uint64_t offset, unsigned width, bool write,
                                     uint64_t value) noexcept;
            static void format_device_status(const status_snapshot &snap, void (*log_text_fn)(const char *),
                                             void (*log_hex_fn)(uint64_t)) noexcept;

            [[nodiscard]] bool attached() const noexcept {
                return _attached;
            }

            [[nodiscard]] bool probed() const noexcept {
                return _probed;
            }

            [[nodiscard]] bool iommu_bound() const noexcept {
                return _dma_count > 0;
            }

            [[nodiscard]] size_t dma_mapping_count() const noexcept {
                return _dma_count;
            }

            [[nodiscard]] bool iommu_quarantined() const noexcept {
                return _quarantined_dma_count > 0;
            }

            [[nodiscard]] pci_bdf bdf() const noexcept {
                return _bdf;
            }

            [[nodiscard]] uint8_t msi_cap() const noexcept {
                return _msi_cap;
            }

            [[nodiscard]] uint8_t msix_cap() const noexcept {
                return _msix_cap;
            }

            [[nodiscard]] uint16_t msix_table_size() const noexcept {
                return _msix_table_size;
            }

        private:
            struct dma_mapping {
                    uint64_t gpa{};
                    uint64_t hpa{};
                    uint64_t size{};
                    bool active{};
                    bool unmapped{};
                    bool quarantined{};
            };

            pci_bdf _bdf{};
            pci_cfg_ops _cfg{};
            iommu_ops _iommu{};
            pci_bar_info _bars[6]{};
            dma_mapping _dma_mappings[kMaxDmaMappings]{};
            size_t _dma_count{};
            size_t _quarantined_dma_count{};
            uint16_t _msix_table_size{};
            uint8_t _msi_cap{};
            uint8_t _msix_cap{};
            bool _attached{};
            bool _probed{};
    };

}  // namespace syle

#endif /* SYLE_HV_HVDEV_HPP */
