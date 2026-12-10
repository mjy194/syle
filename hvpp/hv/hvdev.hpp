#ifndef SYLE_HV_HVDEV_HPP
#define SYLE_HV_HVDEV_HPP

#include <cstddef>

#include "hv_types.hpp"

namespace syle {

    /* Physical PCI passthrough hardware primitive wrapper (for vmm::devmgr).
     * Consolidates pci_pt_hw config/BAR/quiesce/MSI-X primitives and IOMMU binding. */
    class hvdev final {
        public:
            static constexpr size_t kMaxDmaMappings = 16;

            constexpr hvdev() noexcept = default;
            ~hvdev() noexcept {
                if (_dma_count != 0)
                    __builtin_trap();
            }
            hvdev(const hvdev &) = delete;
            hvdev &operator=(const hvdev &) = delete;

            [[nodiscard]] hv_status probe(pci_bdf bdf, const pci_cfg_ops &cfg) noexcept;
            [[nodiscard]] hv_status quiesce_and_reset(unsigned max_polls = 1000u) noexcept;
            [[nodiscard]] hv_status bind_iommu(const iommu_ops &iommu, uint64_t gpa, uint64_t hpa, uint64_t size,
                                               unsigned perms) noexcept;
            [[nodiscard]] hv_status unbind_iommu(uint64_t gpa, uint64_t size) noexcept;

            [[nodiscard]] hv_status read_bar(uint8_t index, pci_bar_info &out) const noexcept;
            [[nodiscard]] hv_status configure_msix(volatile uint32_t *table, uint16_t entry, uint64_t addr,
                                                   uint32_t data, bool masked) noexcept;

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
            bool _probed{};
    };

}  // namespace syle

#endif /* SYLE_HV_HVDEV_HPP */
