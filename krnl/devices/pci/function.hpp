#pragma once

#include "config.hpp"
#include "dma.hpp"
#include "interrupts.hpp"

namespace krnl::pci {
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


    [[nodiscard]] uint8_t find_cap(const pci_cfg_ops &, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t id) noexcept;
    inline uint16_t read16(const pci_cfg_ops &ops, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) noexcept {
        const uint32_t v = ops.read32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(off & 0xfcu));
        return static_cast<uint16_t>(v >> ((off & 2u) * 8u));
    }

    // One configuration snapshot per physical function. A failed close leaves
    // the device and all outstanding cleanup receipts with the same owner.
    class function final {
        public:
            constexpr function() noexcept = default;
            ~function() noexcept { if (_held || _table.held()) __builtin_trap(); }
            function(const function &) = delete;
            function &operator=(const function &) = delete;
            [[nodiscard]] status acquire(pci_bdf bdf, const pci_cfg_ops &cfg) noexcept;
            [[nodiscard]] bool quiesce(unsigned polls = 1000u) noexcept;
            [[nodiscard]] bool probe_bars(probed_bar (&bars)[6], overlap_fn overlaps = nullptr,
                                          void *ctx = nullptr) noexcept;
            [[nodiscard]] bool prepare_msix(volatile uint32_t *table, const msix_layout &layout) noexcept;
            [[nodiscard]] bool sync_interrupts(uint32_t apic, uint32_t vector, unsigned count, uint64_t unmasked,
                                               uint16_t msix_control, bool msi_active) noexcept;
            [[nodiscard]] bool restore() noexcept;
            [[nodiscard]] uint8_t msi_cap() const noexcept { return _saved.msi_cap; }
            [[nodiscard]] uint8_t msix_cap() const noexcept { return _saved.msix_cap; }
            [[nodiscard]] uint8_t pm_cap() const noexcept { return _saved.pm_cap; }
            [[nodiscard]] bool msi_64bit() const noexcept { return (_saved.msi_ctl & 0x80u) != 0u; }
            [[nodiscard]] uint16_t msix_control() const noexcept { return _saved.msix_ctl; }
            [[nodiscard]] bool held() const noexcept { return _held; }
            [[nodiscard]] pci_bdf bdf() const noexcept { return _bdf; }
            [[nodiscard]] uint32_t read32(uint8_t off) const noexcept {
                return _cfg.read32(_cfg.ctx, _bdf.bus, _bdf.dev, _bdf.fn, off);
            }
            void write32(uint8_t off, uint32_t value) noexcept {
                if (_dma.bound() && !_dma.quarantined())
                    _cfg.write32(_cfg.ctx, _bdf.bus, _bdf.dev, _bdf.fn, off, value);
            }
            void write16(uint8_t off, uint16_t value) noexcept {
                if (_dma.bound() && !_dma.quarantined())
                    _cfg.write16(_cfg.ctx, _bdf.bus, _bdf.dev, _bdf.fn, off, value);
            }
            [[nodiscard]] dma_mappings &dma() noexcept { return _dma; }
            [[nodiscard]] const dma_mappings &dma() const noexcept { return _dma; }
        private:
            [[nodiscard]] bool restore_bar() noexcept;
            pci_bdf _bdf{};
            pci_cfg_ops _cfg{};
            saved_cfg _saved{};
            dma_mappings _dma{};
            msix_table _table{};
            bool _held{}, _probed{};
            uint8_t _bar_reg{};
            bool _bar_wide{};
            uint32_t _bar_lo{}, _bar_hi{};
    };
}  // namespace krnl::pci
