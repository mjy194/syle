#pragma once

#include <cstdint>

namespace krnl::pci {
    struct pci_bdf {
        uint16_t segment{};
        uint8_t bus{};
        uint8_t dev{};
        uint8_t fn{};

        [[nodiscard]] constexpr uint16_t packed() const noexcept {
            return static_cast<uint16_t>((static_cast<uint16_t>(bus) << 8) |
                                         (static_cast<uint16_t>(dev & 0x1fu) << 3) |
                                         static_cast<uint16_t>(fn & 0x7u));
        }
    };

    struct pci_cfg_ops {
        void *ctx{};
        uint32_t (*read32)(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) noexcept {};
        void (*write32)(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t value) noexcept {};
        void (*write16)(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint16_t value) noexcept {};
    };
}  // namespace krnl::pci
