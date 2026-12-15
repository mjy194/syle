#include "bus_binding.hpp"

namespace {

    using syle::vm_detail::bus_binding;
    constexpr uint64_t ioapic_base = 0xfec00000;
    constexpr uint64_t hpet_base = 0xfed00000;
    constexpr uint64_t page_mask = ~UINT64_C(4095);

    constexpr bool port_width(unsigned w) noexcept {
        return w == 1 || w == 2 || w == 4;
    }

    constexpr bool ranges_overlap(uint64_t a_base, uint64_t a_size, uint64_t b_base, uint64_t b_size) noexcept {
        if (!a_size || !b_size)
            return false;
        const uint64_t a_last = a_base + (a_size - 1u);
        const uint64_t b_last = b_base + (b_size - 1u);
        return a_base <= b_last && b_base <= a_last;
    }

    constexpr bool range_contains(uint64_t base, uint64_t size, uint64_t addr, uint64_t width) noexcept {
        if (!size || !width)
            return false;
        const uint64_t last = base + (size - 1u);
        const uint64_t req_last = addr + (width - 1u);
        return addr >= base && req_last <= last;
    }

}  // namespace

namespace syle {

    bool bus::register_pio(uint16_t base, uint32_t size, void *ctx, const dev_ops *ops) noexcept {
        if (!ops || !ops->pio || !size || size > UINT32_C(0x10000) - base)
            return false;
        size_t free_slot = kMaxPioRanges;
        for (size_t i = 0; i < kMaxPioRanges; ++i) {
            if (_pio[i].active) {
                if (ranges_overlap(_pio[i].base, _pio[i].size, base, size))
                    return false;
            } else if (free_slot == kMaxPioRanges) {
                free_slot = i;
            }
        }
        if (free_slot == kMaxPioRanges)
            return false;
        _pio[free_slot] = {base, size, true, ctx, ops};
        return true;
    }

    bool bus::unregister_pio(uint16_t base, uint32_t size, const void *ctx) noexcept {
        for (size_t i = 0; i < kMaxPioRanges; ++i) {
            if (_pio[i].active && _pio[i].base == base && _pio[i].size == size && _pio[i].ctx == ctx) {
                _pio[i] = {};
                return true;
            }
        }
        return false;
    }

    bool bus::register_mmio(uint64_t base, uint64_t size, void *ctx, const dev_ops *ops) noexcept {
        if (!ops || !ops->mmio || !size || base > UINT64_MAX - (size - 1u))
            return false;
        size_t free_slot = kMaxMmioRanges;
        for (size_t i = 0; i < kMaxMmioRanges; ++i) {
            if (_mmio[i].active) {
                if (ranges_overlap(_mmio[i].base, _mmio[i].size, base, size))
                    return false;
            } else if (free_slot == kMaxMmioRanges) {
                free_slot = i;
            }
        }
        if (free_slot == kMaxMmioRanges)
            return false;
        _mmio[free_slot] = {base, size, true, ctx, ops};
        return true;
    }

    bool bus::unregister_mmio(uint64_t base, uint64_t size, const void *ctx) noexcept {
        for (size_t i = 0; i < kMaxMmioRanges; ++i) {
            if (_mmio[i].active && _mmio[i].base == base && _mmio[i].size == size && _mmio[i].ctx == ctx) {
                _mmio[i] = {};
                return true;
            }
        }
        return false;
    }

    bool bus::register_pci(uint8_t dev, void *ctx, const dev_ops *ops) noexcept {
        if (dev >= kMaxPciDevs || !ops || !ops->pci_cfg || _pci[dev].active)
            return false;
        _pci[dev] = {true, ctx, ops};
        return true;
    }

    bool bus::unregister_pci(uint8_t dev, const void *ctx) noexcept {
        if (dev >= kMaxPciDevs || !_pci[dev].active || _pci[dev].ctx != ctx)
            return false;
        _pci[dev] = {};
        return true;
    }

    bool bus::register_device(void *ctx, const dev_ops *ops) noexcept {
        if (!ops || (!ops->tick && !ops->poll_irq && !ops->try_close))
            return false;
        size_t free_slot = kMaxDevices;
        for (size_t i = 0; i < kMaxDevices; ++i) {
            if (_devs[i].active) {
                if (_devs[i].ctx == ctx && _devs[i].ops == ops)
                    return false;
            } else if (free_slot == kMaxDevices) {
                free_slot = i;
            }
        }
        if (free_slot == kMaxDevices)
            return false;
        _devs[free_slot] = {true, ctx, ops};
        return true;
    }

    bool bus::unregister_device(const void *ctx, const dev_ops *ops) noexcept {
        for (size_t i = 0; i < kMaxDevices; ++i) {
            if (_devs[i].active && _devs[i].ctx == ctx && _devs[i].ops == ops) {
                _devs[i] = {};
                return true;
            }
        }
        return false;
    }

    size_t bus::pio_count() const noexcept {
        size_t n = 0;
        for (size_t i = 0; i < kMaxPioRanges; ++i)
            n += _pio[i].active ? 1u : 0u;
        return n;
    }

    size_t bus::mmio_count() const noexcept {
        size_t n = 0;
        for (size_t i = 0; i < kMaxMmioRanges; ++i)
            n += _mmio[i].active ? 1u : 0u;
        return n;
    }

    size_t bus::pci_count() const noexcept {
        size_t n = 0;
        for (size_t i = 0; i < kMaxPciDevs; ++i)
            n += _pci[i].active ? 1u : 0u;
        return n;
    }

    size_t bus::device_count() const noexcept {
        size_t n = 0;
        for (size_t i = 0; i < kMaxDevices; ++i)
            n += _devs[i].active ? 1u : 0u;
        return n;
    }

    bool bus::tick_failed() const noexcept {
        return _tick_failed || (_binding && _binding->tick_failed && *_binding->tick_failed);
    }

    bool bus::pio(uint16_t port, uint8_t w, bool wr, uint64_t &val) noexcept {
        if (!port_width(w) || w > 0x10000u - port)
            return false;
        for (size_t i = 0; i < kMaxPioRanges; ++i) {
            const auto &e = _pio[i];
            if (e.active && range_contains(e.base, e.size, port, w)) {
                uint64_t staged = val;
                if (!e.ops->pio(e.ctx, port, w, wr, staged))
                    return false;
                val = staged;
                return true;
            }
        }
        if (!_binding || !_binding->port_access)
            return false;
        uint64_t staged = val;
        if (!_binding->port_access(*_binding, port, w, wr, staged))
            return false;
        val = staged;
        return true;
    }

    bool bus::mmio(uint64_t gpa, uint8_t w, bool wr, uint64_t &val) noexcept {
        if ((!port_width(w) && w != 8) || gpa > UINT64_MAX - (w - 1u))
            return false;
        if (_binding && _binding->claims_mmio && _binding->claims_mmio(*_binding, gpa)) {
            uint64_t staged = val;
            if (!_binding->passthrough || !_binding->passthrough(*_binding, gpa, w, wr, staged))
                return false;
            val = staged;
            return true;
        }
        for (size_t i = 0; i < kMaxMmioRanges; ++i) {
            const auto &e = _mmio[i];
            if (e.active && range_contains(e.base, e.size, gpa, w)) {
                uint64_t staged = val;
                if (!e.ops->mmio(e.ctx, gpa, w, wr, staged))
                    return false;
                val = staged;
                return true;
            }
        }
        if (!_binding)
            return false;
        const auto &b = *_binding;
        bus_binding::access op{};
        if ((gpa & page_mask) == ioapic_base && w == 4)
            op = b.ioapic;
        else if ((gpa & page_mask) == hpet_base)
            op = b.hpet;
        uint64_t staged = val;
        if (!op || !op(b, gpa, w, wr, staged))
            return false;
        val = staged;
        return true;
    }

    bool bus::pci_cfg(uint8_t dev, uint16_t off, uint8_t w, bool wr, uint64_t &val) noexcept {
        if (dev >= 32 || !port_width(w) || off >= 4096 || w > 4096u - off || (off & (w - 1u)))
            return false;
        if (_binding && _binding->claims_pci && _binding->claims_pci(*_binding, dev)) {
            uint64_t staged = val;
            if (!_binding->physical_cfg || !_binding->physical_cfg(*_binding, dev, off, w, wr, staged))
                return false;
            val = staged;
            return true;
        }
        if (_pci[dev].active) {
            uint64_t staged = val;
            if (!_pci[dev].ops->pci_cfg(_pci[dev].ctx, dev, off, w, wr, staged))
                return false;
            val = staged;
            return true;
        }
        if (!_binding || !_binding->virtual_cfg)
            return false;
        uint64_t staged = val;
        if (!_binding->virtual_cfg(*_binding, dev, off, w, wr, staged))
            return false;
        val = staged;
        return true;
    }

    bool bus::poll_irq(uint8_t &vec, uint8_t &dest) noexcept {
        if (tick_failed())
            return false;
        for (size_t i = 0; i < kMaxDevices; ++i) {
            const auto &e = _devs[i];
            if (e.active && e.ops->poll_irq) {
                uint8_t next_vec{}, next_dest{};
                if (e.ops->poll_irq(e.ctx, next_vec, next_dest)) {
                    vec = next_vec;
                    dest = next_dest;
                    return true;
                }
            }
        }
        if (!_binding || !_binding->peek_irq)
            return false;
        uint8_t next_vec{}, next_dest{};
        if (!_binding->peek_irq(*_binding, next_vec, next_dest))
            return false;
        vec = next_vec;
        dest = next_dest;
        return true;
    }

    void bus::tick(uint64_t now) noexcept {
        if (!_tick_failed) {
            for (size_t i = 0; i < kMaxDevices; ++i) {
                const auto &e = _devs[i];
                if (e.active && e.ops->tick && !e.ops->tick(e.ctx, now)) {
                    _tick_failed = true;
                    break;
                }
            }
        }
        if (_binding && _binding->advance && _binding->tick_failed && !*_binding->tick_failed)
            *_binding->tick_failed = !_binding->advance(*_binding, now);
    }

}  // namespace syle
