#include "pt_device.hpp"

namespace syle {

    void pt_device::reset_guest_state() noexcept {
        guest_cmd = 0u;
        guest_msix_ctrl = 0u;
        guest_msi_en = false;
        guest_msi_addr = 0u;
        guest_msi_data = 0u;
        for (unsigned i = 0u; i < kPtMaxMsixEntries; ++i)
            guest_msix[i] = {};
    }

    void pt_device::configure_caps(uint8_t msi_cap_off, uint8_t msix_cap_off, bool msi_is_64bit, bool msix_usable,
                                   const pt_host_cfg_ops &ops, uint8_t pm_cap_off) noexcept {
        msi_cap = msi_cap_off;
        msix_cap = msix_cap_off;
        pm_cap = (pm_cap_off >= 0x40u && pm_cap_off <= 0xf8u) ? pm_cap_off : 0u;
        msi_64bit = msi_is_64bit;
        has_msix = msix_usable;
        hide_msix_cap = false;
        hide_msix_link_is_cap_ptr = false;
        hide_msix_link_off = 0u;
        hide_msix_next = 0u;

        if (pm_cap == 0u && ops.read32 && (ops.read32(ops.ctx, 0x04u) & 0x00100000u) != 0u) {
            uint8_t cur = static_cast<uint8_t>(ops.read32(ops.ctx, 0x34u) & 0xfcu);
            for (unsigned steps = 0u; cur >= 0x40u && steps < 48u; ++steps) {
                const uint32_t cv = ops.read32(ops.ctx, cur);
                if ((cv & 0xffu) == 0x01u) {
                    if (cur <= 0xf8u)
                        pm_cap = cur;
                    break;
                }
                const uint8_t nxt = static_cast<uint8_t>((cv >> 8) & 0xfcu);
                if (nxt == 0u || nxt == cur)
                    break;
                cur = nxt;
            }
        }

        if (msix_cap != 0u && !has_msix && ops.read32) {
            const uint32_t msix_hdr = ops.read32(ops.ctx, msix_cap);
            const uint8_t next_after_msix = static_cast<uint8_t>((msix_hdr >> 8) & 0xfcu);
            uint8_t cur = static_cast<uint8_t>(ops.read32(ops.ctx, 0x34u) & 0xfcu);
            if (cur == msix_cap) {
                hide_msix_cap = true;
                hide_msix_link_is_cap_ptr = true;
                hide_msix_link_off = 0x34u;
                hide_msix_next = next_after_msix;
            } else {
                for (unsigned steps = 0u; cur >= 0x40u && steps < 48u; ++steps) {
                    const uint32_t cv = ops.read32(ops.ctx, cur);
                    const uint8_t nxt = static_cast<uint8_t>((cv >> 8) & 0xfcu);
                    if (nxt == msix_cap) {
                        hide_msix_cap = true;
                        hide_msix_link_is_cap_ptr = false;
                        hide_msix_link_off = cur;
                        hide_msix_next = next_after_msix;
                        break;
                    }
                    if (nxt == 0u || nxt == cur)
                        break;
                    cur = nxt;
                }
            }
        }
    }

    pt_guest_state pt_device::snapshot_guest_state(uint16_t bdf) const noexcept {
        pt_guest_state st{};
        st.valid = true;
        st.bdf = bdf;
        st.guest_cmd = guest_cmd;
        st.guest_msix_ctrl = guest_msix_ctrl;
        st.guest_msi_en = guest_msi_en;
        st.guest_msi_addr = guest_msi_addr;
        st.guest_msi_data = guest_msi_data;
        for (unsigned i = 0u; i < kPtMaxMsixEntries; ++i)
            st.guest_msix[i] = guest_msix[i];
        return st;
    }

    void pt_device::apply_guest_state(const pt_guest_state &st, const pt_host_cfg_ops &ops) noexcept {
        if (!st.valid)
            return;
        guest_cmd = static_cast<uint16_t>(st.guest_cmd & 0x0407u);
        guest_msix_ctrl = has_msix ? static_cast<uint16_t>(st.guest_msix_ctrl & 0xc000u) : 0u;
        guest_msi_en = (msi_cap != 0u) && st.guest_msi_en;
        guest_msi_addr = st.guest_msi_addr;
        guest_msi_data = st.guest_msi_data;
        for (unsigned i = 0u; i < kPtMaxMsixEntries; ++i)
            guest_msix[i] = st.guest_msix[i];

        if (ops.write16)
            ops.write16(ops.ctx, 0x04u, static_cast<uint16_t>(guest_cmd | 0x0400u));
        if (ops.on_guest_cmd_write)
            ops.on_guest_cmd_write(ops.ctx, guest_cmd);
        if (ops.sync_irqs)
            ops.sync_irqs(ops.ctx);
    }

    uint64_t pt_device::compute_msix_unmasked_mask(uint32_t irq_count) const noexcept {
        uint64_t unmasked = 0u;
        if (has_msix && (guest_msix_ctrl & 0x8000u) != 0u && (guest_msix_ctrl & 0x4000u) == 0u) {
            for (uint32_t i = 0u; i < irq_count && i < kPtMaxMsixEntries; ++i) {
                const auto &e = guest_msix[i];
                if ((e.unmasked & 1u) != 0u && (e.data & 0xffu) >= 0x10u)
                    unmasked |= (UINT64_C(1) << i);
            }
        }
        return unmasked;
    }

    bool pt_device::is_msi_active() const noexcept {
        return guest_msi_en && !(has_msix && (guest_msix_ctrl & 0x8000u) != 0u) && ((guest_msi_data & 0xffu) >= 0x10u);
    }

    bool pt_device::resolve_guest_irq(uint32_t local_irq, uint64_t &out_addr, uint32_t &out_data) const noexcept {
        if (has_msix && (guest_msix_ctrl & 0x8000u) != 0u && (guest_msix_ctrl & 0x4000u) == 0u &&
            local_irq < kPtMaxMsixEntries) {
            const auto &e = guest_msix[local_irq];
            if ((e.unmasked & 1u) != 0u) {
                out_addr = (static_cast<uint64_t>(e.addr_hi) << 32) | e.addr_lo;
                out_data = e.data;
                return true;
            }
            return false;
        }
        if (guest_msi_en && local_irq == 0u) {
            out_addr = guest_msi_addr;
            out_data = guest_msi_data;
            return true;
        }
        return false;
    }

    syle_pci_pt_bar_view pt_device::bar_view(unsigned idx) const noexcept {
        if (idx >= 6u || !bars[idx].mmio_registered)
            return {};
        const auto &b = bars[idx];
        return syle_pci_pt_bar_view{b.host_base, b.size, b.guest_base, false, b.wide, false};
    }

    bool pt_device::bar_placement_valid(unsigned idx, uint64_t guest_base, uint64_t host_base,
                                        uint64_t size, bool wide) const noexcept {
        if (idx >= 6u || (wide && idx == 5u) || !host_base)
            return false;
        const syle_pci_pt_bar_view cand{host_base, size, guest_base, false, wide, false};
        if (!vm_devices::pci_pt_bar_range_valid(cand, nullptr))
            return false;
        for (unsigned j = 0u; j < 6u; ++j) {
            if (j == idx || !bars[j].mmio_registered)
                continue;
            if (vm_devices::pci_pt_bars_overlap(cand, bar_view(j)))
                return false;
        }
        return true;
    }

    io_status pt_device::handle_bar_mmio(uint64_t gpa, uint8_t width, bool write, uint64_t &val,
                                         const pt_host_cfg_ops &ops) noexcept {
        if (width != 1u && width != 2u && width != 4u && width != 8u)
            return io_status::rejected;
        for (unsigned i = 0u; i < 6u; ++i) {
            const auto &b = bars[i];
            if (!b.mmio_registered || gpa < b.guest_base)
                continue;
            const uint64_t off = gpa - b.guest_base;
            if (off > b.size || width > b.size - off)
                continue;
            /* Intercept Guest MSI-X vector table and read-only PBA via canonical pci_pt_mapping policy. */
            if (has_msix) {
                syle_pci_pt_msix_entry shadow[kPtMaxMsixEntries]{};
                for (unsigned j = 0u; j < kPtMaxMsixEntries; ++j) {
                    shadow[j] = {
                        guest_msix[j].addr_lo,
                        guest_msix[j].addr_hi,
                        guest_msix[j].data,
                        (guest_msix[j].unmasked & 1u) != 0u ? 0u : 1u,
                    };
                }
                syle_pci_pt_irq_state state{};
                state.has_msix = true;
                state.guest_msix_control = guest_msix_ctrl;
                state.msix_table = static_cast<uint32_t>((msix_table_off & ~UINT64_C(7)) | (msix_table_bar & 7u));
                state.msix_pba = has_msix_pba
                                     ? static_cast<uint32_t>((msix_pba_off & ~UINT64_C(7)) | (msix_pba_bar & 7u))
                                     : 7u;
                state.phys_msix_count = msix_phys_count;
                state.irq_count = kPtMaxMsixEntries;
                state.msix = shadow;

                struct pba_read_ctx {
                    const pt_host_cfg_ops *ops;
                    const pt_bar *bars;
                } pctx{&ops, bars};
                auto read_hw_pba = +[](void *raw, unsigned bar, uint64_t pba_offset) -> uint64_t {
                    const auto *c = static_cast<const pba_read_ctx *>(raw);
                    if (!c || !c->ops || !c->ops->bar_mmio_rw || bar >= 6u || !c->bars[bar].mmio_registered)
                        return 0u;
                    const uint64_t bsize = c->bars[bar].size;
                    if (pba_offset > bsize)
                        return 0u;
                    uint64_t bits = 0u;
                    if (bsize - pba_offset >= 8u && (pba_offset & 7u) == 0u) {
                        if (c->ops->bar_mmio_rw(c->ops->ctx, bar, pba_offset, 8u, false, bits))
                            return bits;
                    } else if (bsize - pba_offset >= 4u && (pba_offset & 3u) == 0u) {
                        if (c->ops->bar_mmio_rw(c->ops->ctx, bar, pba_offset, 4u, false, bits))
                            return bits & UINT32_MAX;
                    }
                    return 0u;
                };

                bool handled = false;
                bool sync_needed = false;
                uint64_t staged = val;
                const bool ok = vm_devices::pci_pt_msix_mmio_access(
                    state, i, off, width, write, staged, &pctx, read_hw_pba, 0u, handled, sync_needed);
                if (handled) {
                    if (!ok)
                        return io_status::rejected;
                    if (write) {
                        for (unsigned j = 0u; j < kPtMaxMsixEntries; ++j) {
                            guest_msix[j].addr_lo = shadow[j].address_lo;
                            guest_msix[j].addr_hi = shadow[j].address_hi;
                            guest_msix[j].data = shadow[j].data;
                            guest_msix[j].unmasked = ((shadow[j].control & 1u) == 0u) ? 1u : 0u;
                        }
                        if (sync_needed && ops.sync_irqs)
                            ops.sync_irqs(ops.ctx);
                    } else {
                        val = staged;
                    }
                    return io_status::ok;
                }
            }
            if ((off & (width - 1u)) != 0u)
                return io_status::rejected;
            if (!ops.bar_mmio_rw)
                return io_status::fault;
            return ops.bar_mmio_rw(ops.ctx, i, off, width, write, val) ? io_status::ok : io_status::fault;
        }
        return io_status::rejected;
    }

    bool pt_device::handle_cfg_rw(unsigned reg_off, uint8_t width, bool write, uint64_t &val,
                                  const pt_host_cfg_ops &ops) noexcept {
        if (!vm_devices::pci_pt_cfg_access_valid(reg_off, width) || !ops.read32)
            return false;

        const uint8_t aligned = static_cast<uint8_t>(reg_off & 0xfcu);
        const unsigned shift = (reg_off & 3u) * 8u;
        const uint32_t mask = (width == 1u) ? 0xffu : (width == 2u) ? 0xffffu : 0xffffffffu;

        /* Virtualize BAR registers (0x10..0x27) to expose guest MMIO windows & sizing probes. */
        if (aligned >= 0x10u && aligned <= 0x24u) {
            const unsigned idx = (aligned - 0x10u) / 4u;
            const bool is_hi = (idx > 0u && bars[idx - 1u].mmio_registered && bars[idx - 1u].wide);
            const unsigned base_idx = is_hi ? (idx - 1u) : idx;
            auto &b = bars[base_idx];
            if (write) {
                if (width == 4u && b.mmio_registered) {
                    const uint32_t wv = static_cast<uint32_t>(val);
                    if (is_hi)
                        b.probe_hi = (wv == 0xffffffffu);
                    else
                        b.probe_lo = ((wv & ~0xfu) == 0xfffffff0u);
                }
                return true;
            }
            uint32_t dv = 0u;
            if (b.mmio_registered) {
                if (is_hi) {
                    const uint32_t sz_hi = static_cast<uint32_t>((~(b.size - 1u)) >> 32);
                    dv = b.probe_hi ? sz_hi : static_cast<uint32_t>(b.guest_base >> 32);
                } else {
                    const uint32_t sz_lo = static_cast<uint32_t>(~(b.size - 1u)) & ~0xfu;
                    dv = b.probe_lo ? (sz_lo | (b.flags & 0xfu))
                                    : (static_cast<uint32_t>(b.guest_base & 0xfffffff0u) | (b.flags & 0xfu));
                }
            }
            val = (dv >> shift) & mask;
            return true;
        }

        /* Hide unavailable MSI-X capability completely when falling back to MSI. */
        if (hide_msix_cap && msix_cap != 0u && aligned >= msix_cap && aligned < static_cast<uint8_t>(msix_cap + 12u)) {
            if (!write)
                val = 0u;
            return true;
        }

        /* Virtualize MSI address/data registers on read so Guest sees its programmed vector. */
        if (!write && msi_cap != 0u) {
            const uint8_t data_off = static_cast<uint8_t>(msi_cap + (msi_64bit ? 12u : 8u));
            if (aligned == static_cast<uint8_t>(msi_cap + 4u)) {
                const uint32_t dv = static_cast<uint32_t>(guest_msi_addr & 0xffffffffu);
                val = (dv >> shift) & mask;
                return true;
            }
            if (msi_64bit && aligned == static_cast<uint8_t>(msi_cap + 8u)) {
                const uint32_t dv = static_cast<uint32_t>(guest_msi_addr >> 32);
                val = (dv >> shift) & mask;
                return true;
            }
            if (aligned == data_off) {
                const uint32_t dv = guest_msi_data;
                val = (dv >> shift) & mask;
                return true;
            }
        }

        if (!write) {
            uint32_t raw = ops.read32(ops.ctx, aligned);
            if (hide_msix_cap && aligned == hide_msix_link_off) {
                if (hide_msix_link_is_cap_ptr)
                    raw = (raw & 0xffffff00u) | static_cast<uint32_t>(hide_msix_next);
                else
                    raw = (raw & 0xffff00ffu) | (static_cast<uint32_t>(hide_msix_next) << 8);
            }
            val = (raw >> shift) & mask;
            return true;
        }

        /* Command/Status register (0x04): preserve INTx Disable (bit 10) across 1/2/4-byte writes. */
        if (aligned == 0x04u) {
            if (reg_off == 0x04u) {
                const uint16_t raw_cmd = (width == 1u) ? static_cast<uint16_t>((guest_cmd & 0xff00u) | (val & 0xffu))
                                                       : static_cast<uint16_t>(val & 0xffffu);
                const uint16_t cmd = static_cast<uint16_t>(raw_cmd & 0x0407u);
                guest_cmd = cmd;
                if (ops.write16)
                    ops.write16(ops.ctx, 0x04u, static_cast<uint16_t>(cmd | 0x0400u));
                if (ops.on_guest_cmd_write)
                    ops.on_guest_cmd_write(ops.ctx, cmd);
            }
            if (reg_off == 0x06u && width == 2u) {
                if (ops.write16)
                    ops.write16(ops.ctx, 0x06u, static_cast<uint16_t>(val & 0xffffu));
            } else if (reg_off == 0x04u && width == 4u) {
                if (ops.write16)
                    ops.write16(ops.ctx, 0x06u, static_cast<uint16_t>((val >> 16) & 0xffffu));
            }
            return true;
        }

        /* MSI capability writes: capture Guest address/data/enable and sync physical host vector. */
        if (msi_cap != 0u) {
            const uint8_t data_off = static_cast<uint8_t>(msi_cap + (msi_64bit ? 12u : 8u));
            if (aligned == msi_cap) {
                if ((reg_off == static_cast<unsigned>(msi_cap + 2u) && width == 2u) ||
                    (reg_off == msi_cap && width == 4u)) {
                    const uint16_t mctrl =
                        static_cast<uint16_t>((width == 4u) ? ((val >> 16) & 0xffffu) : (val & 0xffffu));
                    guest_msi_en = (mctrl & 1u) != 0u;
                    if (ops.sync_irqs)
                        ops.sync_irqs(ops.ctx);
                }
                return true;
            }
            if (aligned == static_cast<uint8_t>(msi_cap + 4u) && width == 4u) {
                guest_msi_addr = (guest_msi_addr & UINT64_C(0xffffffff00000000)) | static_cast<uint32_t>(val);
                if (ops.sync_irqs)
                    ops.sync_irqs(ops.ctx);
                return true;
            }
            if (msi_64bit && aligned == static_cast<uint8_t>(msi_cap + 8u) && width == 4u) {
                guest_msi_addr =
                    (guest_msi_addr & UINT64_C(0xffffffff)) | (static_cast<uint64_t>(static_cast<uint32_t>(val)) << 32);
                if (ops.sync_irqs)
                    ops.sync_irqs(ops.ctx);
                return true;
            }
            if (aligned == data_off && (width == 2u || width == 4u)) {
                guest_msi_data = static_cast<uint16_t>(val & 0xffffu);
                if (ops.sync_irqs)
                    ops.sync_irqs(ops.ctx);
                return true;
            }
        }

        /* MSI-X control sync (handles 16-bit ctrl or 32-bit cap header writes). */
        if (has_msix && msix_cap != 0u && aligned == msix_cap) {
            if ((reg_off == static_cast<unsigned>(msix_cap + 2u) && width == 2u) ||
                (reg_off == msix_cap && width == 4u)) {
                const uint16_t xctrl = static_cast<uint16_t>((width == 4u) ? ((val >> 16) & 0xffffu) : (val & 0xffffu));
                guest_msix_ctrl = static_cast<uint16_t>(xctrl & 0xc000u);
                if (ops.sync_irqs)
                    ops.sync_irqs(ops.ctx);
            }
            return true;
        }

        /* Managed PMCSR (pm_cap + 4): explicitly covered by physical save_cfg/restore_cfg. */
        if (pm_cap != 0u && reg_off == static_cast<unsigned>(pm_cap + 4u) && (width == 2u || width == 4u)) {
            if (ops.write16)
                ops.write16(ops.ctx, static_cast<uint8_t>(pm_cap + 4u), static_cast<uint16_t>(val & 0xffffu));
            return true;
        }

        /* Default-deny all unsnapshotted configuration registers (e.g. 0x30 ROM BAR, PCIe, vendor offsets). */
        return false;
    }

}  // namespace syle
