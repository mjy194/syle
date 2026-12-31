#pragma once

#include "config.hpp"

namespace krnl::pci {
    struct msix_layout {
            uint32_t table_reg{};
            uint32_t pba_reg{};
            unsigned phys_count{};
            unsigned irq_count{};
    };

    [[nodiscard]] bool validate_msix(uint16_t ctrl, uint32_t table_reg, uint32_t pba_reg,
                                     const uint64_t sizes[6], const bool mapped[6], unsigned limit,
                                     unsigned remaining, msix_layout &out) noexcept;
    void mask_interrupts(const pci_cfg_ops &, uint8_t bus, uint8_t dev, uint8_t fn,
                         uint8_t msi_cap, uint8_t msix_cap) noexcept;

    // Keep original vector controls for the entire table. Only assigned vectors
    // have their message address/data replaced. The physical owner is independent
    // of the VM model's guest-visible MSI-X shadow.
    class msix_table final {
        public:
            static constexpr unsigned max_vectors = 64;
            constexpr msix_table() noexcept = default;
            ~msix_table() noexcept {
                if (_table != nullptr || _physical != 0u || _assigned != 0u)
                    __builtin_trap();
            }
            msix_table(const msix_table &) = delete;
            msix_table &operator=(const msix_table &) = delete;
            [[nodiscard]] bool prepare(volatile uint32_t *table, const msix_layout &layout) noexcept;
            [[nodiscard]] bool restore() noexcept;
            [[nodiscard]] bool held() const noexcept { return _table != nullptr; }
        private:
            friend class function;
            volatile uint32_t *_table{};
            unsigned _physical{}, _assigned{};
            uint32_t _control[2048]{};
            uint32_t _messages[max_vectors][3]{};
    };
}  // namespace krnl::pci
