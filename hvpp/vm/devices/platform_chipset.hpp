#ifndef SYLE_VM_DEVICES_PLATFORM_CHIPSET_HPP
#define SYLE_VM_DEVICES_PLATFORM_CHIPSET_HPP

#include <cstdint>

#include "../../support/atomic_tx_guard.hpp"
#include "vdev.hpp"

namespace syle::vm_devices {

    /* Consolidated freestanding C++20 PC/Q35 platform chipset device:
     * unifies Port 0x92 (Fast A20 / Reset), ACPI PMTimer (0x608), PCI CF8/CFC host bridge,
     * CMOS 0x70/0x71 index/data, and Reset Control 0xCF9 under one atomic fail-closed controller. */
    class platform_chipset final {
        public:
            static constexpr uint16_t kPortCmosIndex = 0x0070u;
            static constexpr uint16_t kPortCmosData = 0x0071u;
            static constexpr uint16_t kPort92 = 0x0092u;
            static constexpr uint16_t kPortPmTimer = 0x0608u;
            static constexpr uint16_t kPortPciAddr = 0x0cf8u;
            static constexpr uint16_t kPortPciData = 0x0cfcu;
            static constexpr uint16_t kPortResetCtrl = 0x0cf9u;

            platform_chipset() noexcept = default;
            platform_chipset(const platform_chipset &) = delete;
            platform_chipset &operator=(const platform_chipset &) = delete;
            platform_chipset(platform_chipset &&) = delete;
            platform_chipset &operator=(platform_chipset &&) = delete;

            [[nodiscard]] bool bind(const irq_sink &sink, void *clock_ctx = nullptr,
                                    uint32_t (*read_pm_ticks)(void *) noexcept = nullptr) noexcept;
            void reset() noexcept;

            [[nodiscard]] bool handles_pio(uint16_t port) const noexcept;
            [[nodiscard]] bool pio_read(uint32_t owner_cpu, uint16_t port, uint8_t width, uint32_t &out) noexcept;
            [[nodiscard]] bool pio_write(uint32_t owner_cpu, uint16_t port, uint8_t width, uint32_t value) noexcept;

            [[nodiscard]] bool a20_enabled() const noexcept { return (_port92 & 0x02u) != 0u; }
            [[nodiscard]] bool failed() const noexcept { return _tx.is_failed(); }

        private:
            detail::atomic_tx_state _tx{};
            irq_sink _sink{};
            void *_clock_ctx{};
            uint32_t (*_read_pm_ticks)(void *) noexcept {};
            uint8_t _cmos_index{};
            uint8_t _cmos_regs[128]{};
            uint8_t _port92{0x02u};
            uint32_t _pci_addr{};
            bool _bound{};
    };

}  // namespace syle::vm_devices
#endif /* SYLE_VM_DEVICES_PLATFORM_CHIPSET_HPP */
