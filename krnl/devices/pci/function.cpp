#include "function.hpp"

namespace krnl::pci {
    [[nodiscard]] uint8_t find_cap(const pci_cfg_ops &ops,
                                   uint8_t bus, uint8_t dev, uint8_t fn, uint8_t cap_id) noexcept {
        if (!ops.read32 || !(ops.read32(ops.ctx, bus, dev, fn, 4u) & 0x00100000u))
            return 0;
        auto ptr = static_cast<uint8_t>(ops.read32(ops.ctx, bus, dev, fn, 0x34u) & 0xfcu);
        for (unsigned n = 0; ptr >= 0x40u && n < 48u; ++n) {
            const uint32_t hdr = ops.read32(ops.ctx, bus, dev, fn, ptr);
            if ((hdr & 0xffu) == cap_id)
                return ptr;
            ptr = static_cast<uint8_t>((hdr >> 8) & 0xfcu);
        }
        return 0;
    }

    namespace {
        bool decode_probed_bar(uint32_t lo, uint32_t hi, uint32_t ml, uint32_t mh,
                               probed_bar &b) noexcept {
            b = {};
            const bool io = (lo & 1u) != 0u;
            const bool wide = !io && (lo & 6u) == 4u;
            if (!io && (lo & 6u) && !wide)
                return false;
            uint64_t mask = ml & (io ? ~3u : ~15u);
            if (!mask && (!wide || !mh))
                return true;
            if (wide)
                mask |= static_cast<uint64_t>(mh) << 32u;
            const uint64_t size = wide ? (~mask + 1u) : static_cast<uint32_t>(~static_cast<uint32_t>(mask) + 1u);
            const uint64_t host = (lo & (io ? ~3u : ~15u)) | (wide ? (static_cast<uint64_t>(hi) << 32u) : 0u);
            if (!size || (size & (size - 1u)) || !host || (host & (size - 1u)))
                return false;
            if (io && (size > 0x10000u || host > 0x10000u - size))
                return false;
            if (!io && (size > 0x20000000u || host > UINT64_MAX - size))
                return false;
            b.host = host;
            b.size = size;
            b.flags = lo & (io ? 3u : 15u);
            b.io = io;
            b.wide = wide;
            return true;
        }
    }

    static void save_cfg(const pci_cfg_ops &ops,
                  uint8_t bus, uint8_t dev, uint8_t fn,
                  uint8_t msi_cap, uint8_t msix_cap,
                  saved_cfg &out) noexcept {
        out = {};
        if (!ops.read32)
            return;
        out.msi_cap = msi_cap;
        out.msix_cap = msix_cap;
        out.command = read16(ops, bus, dev, fn, 4u);
        if (msi_cap) {
            out.msi_ctl = read16(ops, bus, dev, fn, static_cast<uint8_t>(msi_cap + 2u));
            const bool msi_64bit = (out.msi_ctl & 0x0080u) != 0u;
            out.msi_addr_lo = ops.read32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 4u));
            if (msi_64bit)
                out.msi_addr_hi = ops.read32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 8u));
            out.msi_data = read16(ops, bus, dev, fn, static_cast<uint8_t>(msi_cap + (msi_64bit ? 12u : 8u)));
            if ((out.msi_ctl & 0x0100u) != 0u)
                out.msi_mask = ops.read32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + (msi_64bit ? 16u : 12u)));
        }
        out.msix_ctl = msix_cap ? read16(ops, bus, dev, fn, static_cast<uint8_t>(msix_cap + 2u)) : 0u;
        out.pm_cap = find_cap(ops, bus, dev, fn, 1u);
        out.pm_csr = out.pm_cap ? read16(ops, bus, dev, fn, static_cast<uint8_t>(out.pm_cap + 4u)) : 0u;
    }

    static bool restore_cfg(const pci_cfg_ops &ops, uint8_t bus, uint8_t dev, uint8_t fn,
                            const saved_cfg &saved) noexcept {
        /* Restore saved fields in exact reverse order of save_cfg:
         * PMCSR -> MSI-X control -> MSI (with MSI disabled during vector restore) -> Command. */
        /* PME status is W1C; preserve a pending event when restoring controls. */
        if (saved.pm_cap) {
            ops.write16(ops.ctx, bus, dev, fn, static_cast<uint8_t>(saved.pm_cap + 4u),
                        static_cast<uint16_t>(saved.pm_csr & ~0x8000u));
            if ((read16(ops, bus, dev, fn, saved.pm_cap + 4u) ^ saved.pm_csr) & 0x103u)
                return false;
        }
        if (saved.msix_cap) {
            ops.write16(ops.ctx, bus, dev, fn, static_cast<uint8_t>(saved.msix_cap + 2u), saved.msix_ctl);
            if (read16(ops, bus, dev, fn, saved.msix_cap + 2u) != saved.msix_ctl)
                return false;
        }
        if (saved.msi_cap) {
            const bool msi_64bit = (saved.msi_ctl & 0x0080u) != 0u;
            /* Disable MSI while restoring address/data/mask so no half-programmed vector fires. */
            ops.write16(ops.ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + 2u),
                        static_cast<uint16_t>(saved.msi_ctl & ~1u));
            if (read16(ops, bus, dev, fn, saved.msi_cap + 2u) & 1u)
                return false;
            ops.write32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + 4u), saved.msi_addr_lo);
            if (msi_64bit)
                ops.write32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + 8u), saved.msi_addr_hi);
            ops.write16(ops.ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + (msi_64bit ? 12u : 8u)),
                        saved.msi_data);
            if ((saved.msi_ctl & 0x0100u) != 0u)
                ops.write32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + (msi_64bit ? 16u : 12u)),
                            saved.msi_mask);
            const auto cap = saved.msi_cap;
            if (ops.read32(ops.ctx, bus, dev, fn, cap + 4u) != saved.msi_addr_lo ||
                (msi_64bit && ops.read32(ops.ctx, bus, dev, fn, cap + 8u) != saved.msi_addr_hi) ||
                read16(ops, bus, dev, fn, cap + (msi_64bit ? 12u : 8u)) != saved.msi_data ||
                ((saved.msi_ctl & 0x100u) &&
                 ops.read32(ops.ctx, bus, dev, fn, cap + (msi_64bit ? 16u : 12u)) != saved.msi_mask))
                return false;
            ops.write16(ops.ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + 2u), saved.msi_ctl);
            if (read16(ops, bus, dev, fn, cap + 2u) != saved.msi_ctl)
                return false;
        }
        ops.write16(ops.ctx, bus, dev, fn, 4u, saved.command);
        if (read16(ops, bus, dev, fn, 4u) != saved.command)
            return false;
        return true;
    }


    status function::acquire(pci_bdf bdf, const pci_cfg_ops &cfg) noexcept {
        if (_held)
            return status::busy;
        if (bdf.dev >= 32u || bdf.fn >= 8u || !cfg.read32 || !cfg.write32 || !cfg.write16)
            return status::invalid_arg;
        if (bdf.segment || (cfg.read32(cfg.ctx, bdf.bus, bdf.dev, bdf.fn, 0) & 0xffffu) == 0xffffu)
            return status::unsupported;
        const auto msi = find_cap(cfg, bdf.bus, bdf.dev, bdf.fn, 5);
        const auto msix = find_cap(cfg, bdf.bus, bdf.dev, bdf.fn, 0x11);
        if (!msi && !msix)
            return status::unsupported;
        if (msi) {
            const auto ctl = read16(cfg, bdf.bus, bdf.dev, bdf.fn, msi + 2u);
            const unsigned last = ((ctl & 0x80u) ? 12u : 8u) + ((ctl & 0x100u) ? 4u : 0u);
            if (msi + last > 0xfcu)
                return status::invalid_arg;
        }
        if (msix > 0xf4u || find_cap(cfg, bdf.bus, bdf.dev, bdf.fn, 1) > 0xf8u)
            return status::invalid_arg;
        _cfg = cfg;
        _bdf = bdf;
        save_cfg(cfg, bdf.bus, bdf.dev, bdf.fn, msi, msix, _saved);
        _held = true;
        return status::ok;
    }

    bool function::restore_bar() noexcept {
        if (!_bar_reg)
            return true;
        if (_bar_wide)
            _cfg.write32(_cfg.ctx, _bdf.bus, _bdf.dev, _bdf.fn, _bar_reg + 4u, _bar_hi);
        _cfg.write32(_cfg.ctx, _bdf.bus, _bdf.dev, _bdf.fn, _bar_reg, _bar_lo);
        if (read32(_bar_reg) != _bar_lo || (_bar_wide && read32(_bar_reg + 4u) != _bar_hi))
            return false;
        _bar_reg = 0;
        return true;
    }

    bool function::probe_bars(probed_bar (&out_bars)[6], overlap_fn existing_overlap, void *overlap_ctx) noexcept {
        if (!_held || _probed || _bar_reg || _dma.bound())
            return false;
        const auto &ops = _cfg;
        const auto bus = _bdf.bus, dev = _bdf.dev, fn = _bdf.fn;
        // Probing is destructive. Disable decoding and refuse a live bus master.
        const auto command = read16(ops, bus, dev, fn, 4u);
        if (command & 4u)
            return false;
        ops.write16(ops.ctx, bus, dev, fn, 4u, command & ~3u);
        if (read16(ops, bus, dev, fn, 4u) & 7u)
            return false;
        probed_bar tmp[6]{};
        unsigned present = 0;
        for (unsigned i = 0; i < 6u; ++i) {
            const uint8_t reg = static_cast<uint8_t>(0x10u + 4u * i);
            const uint32_t lo = ops.read32(ops.ctx, bus, dev, fn, reg);
            uint32_t hi = 0;
            const bool wide = !(lo & 1u) && (lo & 6u) == 4u;
            if (wide && i == 5u)
                return false;
            if (wide)
                hi = ops.read32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(reg + 4u));
            _bar_reg = reg;
            _bar_lo = lo;
            _bar_hi = hi;
            _bar_wide = wide;
            ops.write32(ops.ctx, bus, dev, fn, reg, UINT32_MAX);
            if (wide)
                ops.write32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(reg + 4u), UINT32_MAX);
            const uint32_t ml = ops.read32(ops.ctx, bus, dev, fn, reg);
            const uint32_t mh = wide ? ops.read32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(reg + 4u)) : 0u;
            if (!restore_bar())
                return false;
            auto &b = tmp[i];
            if (!decode_probed_bar(lo, hi, ml, mh, b))
                return false;
            if (b.size) {
                ++present;
                for (unsigned j = 0; j < i; ++j) {
                    const auto &other = tmp[j];
                    if (other.size && !other.high && other.io == b.io &&
                        other.host < b.host + b.size && b.host < other.host + other.size)
                        return false;
                }
                if (existing_overlap && existing_overlap(overlap_ctx, b.io, b.host, b.size))
                    return false;
            }
            if (wide)
                tmp[++i].high = true;
        }
        if (present == 0u)
            return false;
        ops.write16(ops.ctx, bus, dev, fn, 4u, command);
        if (read16(ops, bus, dev, fn, 4u) != command)
            return false;
        _probed = true;
        _dma.open(_bdf.packed());
        for (unsigned i = 0; i < 6u; ++i)
            out_bars[i] = tmp[i];
        return true;
    }


    bool function::restore() noexcept {
        if (!_held)
            return true;
        if (_dma.bound() || _dma.quarantined())
            return false;
        _dma.close();
        if (!restore_bar() || !_table.restore())
            return false;
        if (!restore_cfg(_cfg, _bdf.bus, _bdf.dev, _bdf.fn, _saved)) {
            // Partial restoration may already have enabled MSI or bus mastering.
            // Retain the snapshot and return to a masked state before retry.
            (void)quiesce();
            return false;
        }
        _held = _probed = false;
        _cfg = {};
        _bdf = {};
        _saved = {};
        return true;
    }
}  // namespace krnl::pci
