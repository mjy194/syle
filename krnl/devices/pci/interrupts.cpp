#include "interrupts.hpp"
#include "function.hpp"

namespace krnl::pci {
    namespace {
        void write_msix_entry(volatile uint32_t *slot, uint64_t addr, uint32_t data, bool masked) noexcept {
            slot[3] = 1u;  // Mask while updating vector entry.
            (void)slot[3]; // Flush posted MMIO mask write before changing address/data.
            slot[0] = static_cast<uint32_t>(addr & 0xffffffffu);
            slot[1] = static_cast<uint32_t>(addr >> 32);
            slot[2] = data;
#if defined(__x86_64__) || defined(__i386__)
            __asm__ volatile("mfence" ::: "memory");
#else
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
            slot[3] = masked ? 1u : 0u;
            (void)slot[3]; // Flush posted MMIO unmask/mask write.
        }
    }

    [[nodiscard]] bool validate_msix(uint16_t msix_ctrl, uint32_t table_reg, uint32_t pba_reg,
                       const uint64_t bar_sizes[6], const bool bar_has_va[6], unsigned max_msix,
                       unsigned irqs_remaining, msix_layout &out) noexcept {
        if (!bar_sizes || !bar_has_va)
            return false;
        const unsigned phys_count = (msix_ctrl & 0x7ffu) + 1u;
        const unsigned t = table_reg & 7u, p = pba_reg & 7u;
        const uint64_t to = table_reg & ~7u, po = pba_reg & ~7u;
        const uint64_t ts = phys_count * 16u, ps = ((phys_count + 63u) / 64u) * 8u;
        if (t >= 6 || p >= 6 || !bar_has_va[t] || !bar_has_va[p] ||
            to > bar_sizes[t] || ts > bar_sizes[t] - to || po > bar_sizes[p] || ps > bar_sizes[p] - po ||
            (t == p && to < po + ps && po < to + ts))
            return false;
        unsigned irq_count = phys_count < max_msix ? phys_count : max_msix;
        if (irq_count > irqs_remaining)
            irq_count = irqs_remaining;
        if (!irq_count)
            return false;
        out = {table_reg, pba_reg, phys_count, irq_count};
        return true;
    }

    void mask_interrupts(const pci_cfg_ops &ops,
                         uint8_t bus, uint8_t dev, uint8_t fn,
                         uint8_t msi_cap, uint8_t msix_cap) noexcept {
        if (!ops.read32 || !ops.write16)
            return;
        if (msi_cap) {
            const uint8_t off = static_cast<uint8_t>(msi_cap + 2u);
            ops.write16(ops.ctx, bus, dev, fn, off, static_cast<uint16_t>(read16(ops, bus, dev, fn, off) & ~1u));
        }
        if (msix_cap) {
            const uint8_t off = static_cast<uint8_t>(msix_cap + 2u);
            const uint16_t ctl = read16(ops, bus, dev, fn, off);
            ops.write16(ops.ctx, bus, dev, fn, off, static_cast<uint16_t>((ctl | 0x4000u) & ~0x8000u));
        }
    }

    static void mask_table(volatile uint32_t *table, unsigned phys_msix_count) noexcept {
        if (!table || !phys_msix_count)
            return;
        for (unsigned i = 0; i < phys_msix_count; ++i)
            table[4u * i + 3u] = 1u;
        (void)table[4u * (phys_msix_count - 1u) + 3u];
    }

    static void program_vectors(const pci_cfg_ops &ops,
                         uint8_t bus, uint8_t dev, uint8_t fn,
                         uint8_t msi_cap, bool msi_64bit,
                         uint8_t msix_cap, unsigned phys_msix_count,
                         volatile uint32_t *table,
                         uint32_t host_bsp_apic_id, uint32_t host_vec_base,
                         unsigned irq_count, uint64_t msix_unmasked_mask,
                         uint16_t guest_msix_control, bool msi_active) noexcept {
        if (!ops.read32 || !ops.write32 || !ops.write16)
            return;
        if (msi_cap) {
            const uint8_t off = static_cast<uint8_t>(msi_cap + 2u);
            ops.write16(ops.ctx, bus, dev, fn, off, static_cast<uint16_t>(read16(ops, bus, dev, fn, off) & ~1u));
        }
        if (msix_cap) {
            const uint8_t off = static_cast<uint8_t>(msix_cap + 2u);
            /* Mask without disabling: preserve hardware pending interrupts. */
            ops.write16(ops.ctx, bus, dev, fn, off, static_cast<uint16_t>(read16(ops, bus, dev, fn, off) | 0x4000u));
        }
        const uint32_t host_address = 0xfee00000u | (host_bsp_apic_id << 12u);
        if (msix_cap && table && phys_msix_count > 0u) {
            const unsigned programmed = irq_count < phys_msix_count ? irq_count : phys_msix_count;
            for (unsigned i = 0; i < programmed; ++i) {
                const bool masked = !(i < 64u && ((msix_unmasked_mask >> i) & 1u));
                write_msix_entry(table + 4u * i, host_address, host_vec_base + i, masked);
            }
            for (unsigned i = programmed; i < phys_msix_count; ++i)
                table[4u * i + 3u] = 1u;
            if (programmed < phys_msix_count)
                (void)table[4u * (phys_msix_count - 1u) + 3u];
            const uint16_t ctl = static_cast<uint16_t>((phys_msix_count - 1u) | (guest_msix_control & 0xc000u));
            ops.write16(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msix_cap + 2u), ctl);
        }
        if (msi_cap && msi_active) {
            ops.write32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 4u), host_address);
            if (msi_64bit)
                ops.write32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 8u), 0u);
            ops.write16(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + (msi_64bit ? 12u : 8u)),
                        static_cast<uint16_t>(host_vec_base));
            const uint16_t ctl = read16(ops, bus, dev, fn, static_cast<uint8_t>(msi_cap + 2u));
            if (ctl & 0x100u)
                ops.write32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + (msi_64bit ? 16u : 12u)), 0u);
            ops.write16(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 2u),
                        static_cast<uint16_t>((ctl & ~0x71u) | 1u));
        }
    }


    bool msix_table::prepare(volatile uint32_t *table, const msix_layout &layout) noexcept {
        if (_table || !table || !layout.irq_count || layout.irq_count > max_vectors ||
            layout.phys_count > 2048 || layout.irq_count > layout.phys_count)
            return false;
        _table = table;
        _physical = layout.phys_count;
        _assigned = layout.irq_count;
        for (unsigned i = 0; i < _physical; ++i)
            _control[i] = table[4 * i + 3];
        for (unsigned i = 0; i < _assigned; ++i)
            for (unsigned j = 0; j < 3; ++j)
                _messages[i][j] = table[4 * i + j];
        mask_table(table, _physical);
        return true;
    }

    bool msix_table::restore() noexcept {
        if (!_table)
            return true;
        // Keep the whole function masked while restoring the original entries.
        for (unsigned i = 0; i < _assigned; ++i) {
            const auto *msg = _messages[i];
            write_msix_entry(_table + 4 * i, msg[0] | (uint64_t{msg[1]} << 32), msg[2], true);
            for (unsigned j = 0; j < 3; ++j)
                if (_table[4 * i + j] != msg[j])
                    return false;
        }
        for (unsigned i = 0; i < _physical; ++i) {
            _table[4 * i + 3] = _control[i];
            if (_table[4 * i + 3] != _control[i])
                return false;
        }
        _table = nullptr;
        _physical = _assigned = 0;
        return true;
    }

    bool function::prepare_msix(volatile uint32_t *table, const msix_layout &layout) noexcept {
        return _probed && msix_cap() && !_dma.bound() &&
               layout.phys_count == (_saved.msix_ctl & 0x7ffu) + 1u && _table.prepare(table, layout);
    }

    bool function::sync_interrupts(uint32_t apic, uint32_t vector, unsigned count, uint64_t unmasked,
                                   uint16_t msix_control, bool msi_active) noexcept {
        if (!_probed || !_dma.bound() || _dma.quarantined() || apic > 255u || vector > 255u ||
            count > 256u - vector || count > (_table.held() ? _table._assigned : 1u) ||
            (msi_active && (!msi_cap() || !count)))
            return false;
        program_vectors(_cfg, _bdf.bus, _bdf.dev, _bdf.fn, msi_cap(), msi_64bit(), msix_cap(),
                        _table._physical, _table._table, apic, vector, count, unmasked, msix_control, msi_active);
        return true;
    }
}  // namespace krnl::pci
