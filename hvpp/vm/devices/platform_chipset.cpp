#include "platform_chipset.hpp"

namespace syle::vm_devices {

    bool platform_chipset::bind(const irq_sink &sink, void *clock_ctx,
                                uint32_t (*read_pm_ticks)(void *) noexcept) noexcept {
        if (_tx.is_busy() || _tx.is_failed())
            return false;
        _sink = sink;
        _clock_ctx = clock_ctx;
        _read_pm_ticks = read_pm_ticks;
        _bound = true;
        return true;
    }

    void platform_chipset::reset() noexcept {
        if (_tx.is_busy()) {
            _tx.latch_failed();
            return;
        }
        _cmos_index = 0;
        for (uint8_t &r : _cmos_regs)
            r = 0;
        _port92 = 0x02u;
        _pci_addr = 0;
        _tx.reset();
    }

    bool platform_chipset::handles_pio(uint16_t port) const noexcept {
        return port == kPortCmosIndex || port == kPortCmosData || port == kPort92 || port == kPortPmTimer ||
               port == kPortResetCtrl || (port >= kPortPciAddr && port <= kPortPciData + 3u);
    }

    bool platform_chipset::pio_read(uint32_t owner_cpu, uint16_t port, uint8_t width, uint32_t &out) noexcept {
        if (!_bound || _tx.is_failed() || (width != 1u && width != 2u && width != 4u))
            return false;
        detail::atomic_tx_guard guard(_tx, owner_cpu);
        if (!guard.admitted())
            return false;

        switch (port) {
            case kPort92:
                if (width != 1u) return false;
                out = _port92;
                guard.commit();
                return true;
            case kPortCmosIndex:
                if (width != 1u) return false;
                out = _cmos_index;
                guard.commit();
                return true;
            case kPortCmosData:
                if (width != 1u) return false;
                out = _cmos_regs[_cmos_index & 0x7fu];
                guard.commit();
                return true;
            case kPortPmTimer:
                if (width != 4u) return false;
                out = _read_pm_ticks ? (_read_pm_ticks(_clock_ctx) & 0x00ffffffu) : 0u;
                guard.commit();
                return true;
            case kPortPciAddr:
                if (width != 4u) return false;
                out = _pci_addr;
                guard.commit();
                return true;
            case kPortResetCtrl:
                if (width != 1u) return false;
                out = 0u;
                guard.commit();
                return true;
            default:
                if (port >= kPortPciData && port <= kPortPciData + 3u) {
                    const bool enabled = (_pci_addr & 0x80000000u) != 0u;
                    const uint32_t bdf = (_pci_addr >> 8) & 0xffffu;
                    const uint32_t reg = (_pci_addr & 0xfcu) + static_cast<uint32_t>(port - kPortPciData);
                    uint32_t val = 0xffffffffu;
                    if (enabled && bdf == 0u) {
                        if ((reg & ~3u) == 0u) val = 0x12378086u;
                        else if ((reg & ~3u) == 0x08u) val = 0x06000002u;
                        else val = 0u;
                        val >>= (reg & 3u) * 8u;
                    }
                    const uint32_t mask = (width == 4u) ? 0xffffffffu : ((1u << (width * 8u)) - 1u);
                    out = val & mask;
                    guard.commit();
                    return true;
                }
                return false;
        }
    }

    bool platform_chipset::pio_write(uint32_t owner_cpu, uint16_t port, uint8_t width, uint32_t value) noexcept {
        if (!_bound || _tx.is_failed() || (width != 1u && width != 2u && width != 4u))
            return false;
        detail::atomic_tx_guard guard(_tx, owner_cpu);
        if (!guard.admitted())
            return false;

        switch (port) {
            case kPort92:
                if (width != 1u) return false;
                _port92 = static_cast<uint8_t>(value & 0x02u);
                if ((value & 0x01u) && _sink.request_reset)
                    _sink.request_reset(_sink.ctx);
                guard.commit();
                return true;
            case kPortResetCtrl:
                if (width != 1u) return false;
                if ((value & 0x04u) && _sink.request_reset)
                    _sink.request_reset(_sink.ctx);
                guard.commit();
                return true;
            case kPortCmosIndex:
                if (width != 1u) return false;
                _cmos_index = static_cast<uint8_t>(value & 0x7fu);
                guard.commit();
                return true;
            case kPortCmosData:
                if (width != 1u) return false;
                _cmos_regs[_cmos_index & 0x7fu] = static_cast<uint8_t>(value & 0xffu);
                guard.commit();
                return true;
            case kPortPciAddr:
                if (width != 4u) return false;
                _pci_addr = value & 0x80fffffcu;
                guard.commit();
                return true;
            default:
                if (port >= kPortPciData && port <= kPortPciData + 3u) {
                    guard.commit();
                    return true;
                }
                return false;
        }
    }

}  // namespace syle::vm_devices
