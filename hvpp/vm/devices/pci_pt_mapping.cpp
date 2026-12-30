#include "pci_pt_mapping.h"
#include "../plat_conf.h"

namespace syle::vm_devices {
    namespace {
        constexpr uint64_t page_bytes = 0x1000;
        constexpr uint64_t large_page_bytes = 0x200000;

        bool assigned(const syle_pci_pt_bar_view &bar) noexcept {
            return bar.size && !bar.high && bar.guest;
        }

        constexpr unsigned msix_bar_index(uint32_t location) noexcept {
            return location & 7u;
        }

        constexpr unsigned cfg_shift(unsigned off) noexcept {
            return (off & 3u) * 8u;
        }

        constexpr uint32_t cfg_mask(unsigned width) noexcept {
            return UINT32_MAX >> ((4u - width) * 8u);
        }
    }  // namespace

    uint32_t pci_pt_vcfg_read_dword(const syle_pci_pt_vcfg_view &view, unsigned reg, void *ctx,
                                    syle_pci_pt_cfg_read_fn read_phys_dword,
                                    syle_pci_pt_cfg_read_fn read_bar_dword) noexcept {
        if (!pci_pt_cfg_access_valid(reg, 4))
            return 0;
        if (reg == 0 || reg == 8 || reg == 0x2c || reg == 0xc) {
            const uint32_t value = read_phys_dword ? read_phys_dword(ctx, reg) : 0;
            return reg == 0xc ? value & ~0x00ff0000u : value;
        }
        if (reg == 4)
            return (view.has_msi || view.has_msix ? 0x00100000u : 0u) | view.guest_cmd;
        if (reg >= 0x10 && reg <= 0x24)
            return read_bar_dword ? read_bar_dword(ctx, (reg - 0x10u) / 4u) : 0;
        if (reg == 0x34) {
            if (view.has_msi)
                return SYLE_PCI_PT_VMSI_CAP;
            if (view.has_msix)
                return SYLE_PCI_PT_VMSIX_CAP;
            return 0;
        }
        if (reg == 0x3c)
            return view.guest_int_line;
        if (view.has_msi) {
            if (reg == SYLE_PCI_PT_VMSI_CAP)
                return 5u | (view.has_msix ? SYLE_PCI_PT_VMSIX_CAP << 8 : 0u) |
                       ((0x80u | static_cast<unsigned>(view.guest_msi_en)) << 16u);
            if (reg == SYLE_PCI_PT_VMSI_CAP + 4)
                return view.guest_msi_addr_lo;
            if (reg == SYLE_PCI_PT_VMSI_CAP + 8)
                return view.guest_msi_addr_hi;
            if (reg == SYLE_PCI_PT_VMSI_CAP + 12)
                return view.guest_msi_data;
        }
        if (view.has_msix) {
            if (reg == SYLE_PCI_PT_VMSIX_CAP) {
                // Active devices have at least one vector; clamp empty synthetic views to one.
                const uint32_t count_bits = view.irq_count ? (view.irq_count - 1u) & 0x7ffu : 0u;
                return 0x11u | ((count_bits | (view.guest_msix_control & 0xc000u)) << 16u);
            }
            if (reg == SYLE_PCI_PT_VMSIX_CAP + 4)
                return view.msix_table;
            if (reg == SYLE_PCI_PT_VMSIX_CAP + 8)
                return view.msix_pba;
        }
        return 0;
    }

    bool pci_pt_cfg_access_valid(unsigned off, unsigned width) noexcept {
        return off < 256u && (width == 1u || width == 2u || width == 4u) && !(off & (width - 1u));
    }

    void pci_pt_cfg_apply_read(uint32_t current, unsigned off, unsigned width, uint64_t &rax) noexcept {
        if (!pci_pt_cfg_access_valid(off, width))
            return;
        const uint32_t mask = cfg_mask(width);
        const uint32_t value = (current >> cfg_shift(off)) & mask;
        rax = width == 4 ? value : (rax & ~static_cast<uint64_t>(mask)) | value;
    }

    uint32_t pci_pt_cfg_merge_write(uint32_t current, unsigned off, unsigned width, uint64_t rax) noexcept {
        if (!pci_pt_cfg_access_valid(off, width))
            return current;
        const uint32_t mask = cfg_mask(width);
        const unsigned shift = cfg_shift(off);
        return (current & ~(mask << shift)) | ((static_cast<uint32_t>(rax) & mask) << shift);
    }

    bool pci_pt_bar_range_valid(const syle_pci_pt_bar_view &bar, bool (*mmio64_valid)(uint64_t, uint64_t)) noexcept {
        if (!assigned(bar) || bar.guest > UINT64_MAX - bar.size)
            return false;
        const uint64_t low = bar.io ? 0xc000 : 0x80000000;
        const uint64_t end = bar.io ? 0xe000 : 0xfeb00000;
        const bool low_range = bar.guest >= low && bar.size <= end - low && bar.guest <= end - bar.size;
        return low_range || (!bar.io && bar.wide && mmio64_valid && mmio64_valid(bar.guest, bar.size));
    }

    bool pci_pt_bars_overlap(const syle_pci_pt_bar_view &a, const syle_pci_pt_bar_view &b) noexcept {
        if (!assigned(a) || !assigned(b) || a.io != b.io)
            return false;
        // Check half-open intervals without computing a possibly overflowing end.
        return a.guest <= b.guest ? b.guest - a.guest < a.size : a.guest - b.guest < b.size;
    }

    bool pci_pt_bar_trapped(const syle_pci_pt_bar_view &bar, unsigned index, bool has_msix, uint32_t msix_table,
                            uint32_t msix_pba, bool large_ept) noexcept {
        const bool msix = has_msix && (index == msix_bar_index(msix_table) || index == msix_bar_index(msix_pba));
        // Sub-page BARs cannot expose unrelated host registers. Large MSI-X BARs still use forwarding.
        return bar.size < page_bytes || (bar.host & (page_bytes - 1)) ||
               (bar.size > large_page_bytes && (!large_ept || msix || (bar.host & (large_page_bytes - 1))));
    }

    void pci_pt_msix_holes(unsigned index, bool has_msix, uint32_t msix_table, uint32_t msix_pba, uint16_t msix_count,
                           syle_pci_pt_mmio_hole (&out_holes)[2]) noexcept {
        out_holes[0] = {};
        out_holes[1] = {};
        if (!has_msix)
            return;
        if (index == msix_bar_index(msix_table))
            out_holes[0] = {msix_table & ~7u, msix_count * 16u};
        if (index == msix_bar_index(msix_pba))
            out_holes[1] = {msix_pba & ~7u, ((msix_count + 63u) / 64u) * 8u};
    }

    uint16_t pci_pt_host_command(uint16_t guest_cmd, bool all_bars_valid) noexcept {
        // Keep host MMIO decode and INTx disable set; only enable bus mastering after validation.
        return static_cast<uint16_t>(0x402u | (guest_cmd & 1u) | (all_bars_valid ? guest_cmd & 4u : 0u));
    }

    namespace {
        uint32_t resolve_lapic_base(const syle_pci_pt_irq_state &state) noexcept {
            return state.lapic_base ? state.lapic_base : static_cast<uint32_t>(plat_conf{}.lapic_base);
        }

        bool valid_msi_message(uint32_t lo, uint32_t hi, uint32_t data, uint32_t lapic_base) noexcept {
            return !hi && (lo & 0xfff00fffu) == (lapic_base & 0xfff00fffu) && !(data & ~0x40ffu) &&
                   (data & 255u) >= 32u && (data & 255u) != 255u;
        }

        bool in_range(uint64_t offset, uint64_t size, uint64_t start, uint64_t length) noexcept {
            return offset >= start && offset - start < length && size <= length - (offset - start);
        }
    }  // namespace

    bool pci_pt_msix_entry_unmasked(const syle_pci_pt_irq_state &state, unsigned index) noexcept {
        if (!state.msix || index >= state.irq_count)
            return false;
        const auto &e = state.msix[index];
        return (state.guest_msix_control & 0xc000u) == 0x8000u && !(e.control & 1u) &&
               valid_msi_message(e.address_lo, e.address_hi, e.data, resolve_lapic_base(state));
    }

    uint64_t pci_pt_msix_unmasked_mask(const syle_pci_pt_irq_state &state) noexcept {
        uint64_t mask = 0;
        const unsigned limit = state.irq_count < 64u ? state.irq_count : 64u;
        for (unsigned i = 0; i < limit; ++i) {
            if (pci_pt_msix_entry_unmasked(state, i))
                mask |= UINT64_C(1) << i;
        }
        return mask;
    }

    bool pci_pt_msi_active(const syle_pci_pt_irq_state &state) noexcept {
        return state.has_msi && state.guest_msi_en && !(state.guest_msix_control & 0x8000u) &&
               valid_msi_message(state.guest_msi_addr_lo, state.guest_msi_addr_hi, state.guest_msi_data,
                                 resolve_lapic_base(state));
    }

    bool pci_pt_vcfg_write_irq(syle_pci_pt_irq_state &state, unsigned reg, uint32_t val,
                               bool &clear_host_pending) noexcept {
        clear_host_pending = false;
        if (state.has_msi && reg >= SYLE_PCI_PT_VMSI_CAP && reg <= SYLE_PCI_PT_VMSI_CAP + 12u) {
            if (reg == SYLE_PCI_PT_VMSI_CAP) {
                const bool was_msix = (state.guest_msix_control & 0x8000u) != 0;
                const bool was_msi = state.guest_msi_en;
                state.guest_msi_en = (val & 0x10000u) != 0;
                if (was_msi != state.guest_msi_en || (state.guest_msi_en && was_msix)) {
                    state.pending = 0;
                    clear_host_pending = true;
                }
                if (state.guest_msi_en)
                    state.guest_msix_control &= ~0x8000u;
            }
            if (reg == SYLE_PCI_PT_VMSI_CAP + 4u)
                state.guest_msi_addr_lo = val;
            if (reg == SYLE_PCI_PT_VMSI_CAP + 8u)
                state.guest_msi_addr_hi = val;
            if (reg == SYLE_PCI_PT_VMSI_CAP + 12u)
                state.guest_msi_data = static_cast<uint16_t>(val);
            return true;
        }
        if (state.has_msix && reg == SYLE_PCI_PT_VMSIX_CAP) {
            const bool was_msix = (state.guest_msix_control & 0x8000u) != 0;
            state.guest_msix_control = static_cast<uint16_t>((val >> 16u) & 0xc000u);
            if (was_msix != ((state.guest_msix_control & 0x8000u) != 0)) {
                state.pending = 0;
                clear_host_pending = true;
            }
            if (state.guest_msix_control & 0x8000u)
                state.guest_msi_en = false;
            return true;
        }
        return false;
    }

    bool pci_pt_msix_mmio_access(syle_pci_pt_irq_state &state, unsigned bar, uint64_t offset, unsigned width,
                                 bool write, uint64_t &value, void *pba_ctx, syle_pci_pt_read_pba_fn read_hw_pba,
                                 uint64_t host_irq_bits, bool &handled, bool &sync_needed) noexcept {
        handled = false;
        sync_needed = false;
        if (!state.has_msix)
            return true;
        uint64_t start = state.msix_table & ~7u;
        uint64_t length = static_cast<uint64_t>(state.phys_msix_count) * 16u;
        if (bar == (state.msix_table & 7u) && width > 0u && offset <= UINT64_MAX - width &&
            offset < start + length && offset + width > start) {
            handled = true;
            if ((width != 4u && width != 8u) || ((offset - start) & (width - 1u)) != 0u ||
                !in_range(offset, width, start, length))
                return false;
            const unsigned index = static_cast<unsigned>((offset - start) / 16u);
            const unsigned word = static_cast<unsigned>(((offset - start) % 16u) / 4u);
            if (word + width / 4u > 4u)
                return false;
            if (index >= state.irq_count) {
                if (!write)
                    value = 0;
                return true;
            }
            if (!state.msix)
                return false;
            auto &shadow = state.msix[index];
            uint32_t entry[4] = {shadow.address_lo, shadow.address_hi, shadow.data, shadow.control};
            if (write) {
                for (unsigned i = 0; i < width / 4u; ++i)
                    entry[word + i] = static_cast<uint32_t>(value >> (32u * i));
                shadow = syle_pci_pt_msix_entry{entry[0], entry[1], entry[2], entry[3] & 1u};
                sync_needed = true;
            } else {
                value = entry[word];
                if (width == 8u)
                    value |= static_cast<uint64_t>(entry[word + 1u]) << 32u;
            }
            return true;
        }
        start = state.msix_pba & ~7u;
        length = ((static_cast<uint64_t>(state.phys_msix_count) + 63u) / 64u) * 8u;
        if (bar == (state.msix_pba & 7u) && width > 0u && offset <= UINT64_MAX - width &&
            offset < start + length && offset + width > start) {
            handled = true;
            if ((width != 4u && width != 8u) || ((offset - start) & (width - 1u)) != 0u ||
                !in_range(offset, width, start, length))
                return false;
            if (!write) {
                const uint64_t hw_bits = read_hw_pba ? read_hw_pba(pba_ctx, bar, start) : 0;
                uint64_t bits = hw_bits | state.pending | host_irq_bits;
                if (state.irq_count < 64u)
                    bits &= (UINT64_C(1) << state.irq_count) - 1u;
                const unsigned shift = static_cast<unsigned>((offset - start) * 8u);
                value = shift >= 64u ? 0u : bits >> shift;
            }
            return true; /* PBA is read-only. */
        }
        return true;
    }

    bool pci_pt_take_pending_irq(syle_pci_pt_irq_state &state, uint64_t newly_latched_bits, uint8_t *guest_vec,
                                 uint8_t *guest_dest) noexcept {
        state.pending |= newly_latched_bits;
        const unsigned limit = state.irq_count < 64u ? state.irq_count : 64u;
        for (unsigned j = 0; j < limit; ++j) {
            if (!(state.pending & (UINT64_C(1) << j)))
                continue;
            uint32_t lo = 0;
            uint32_t data = 0;
            if (state.guest_msix_control & 0x8000u) {
                if (!pci_pt_msix_entry_unmasked(state, j))
                    continue;
                lo = state.msix[j].address_lo;
                data = state.msix[j].data;
            } else {
                if (j || !state.guest_msi_en ||
                    !valid_msi_message(state.guest_msi_addr_lo, state.guest_msi_addr_hi, state.guest_msi_data,
                                       resolve_lapic_base(state)))
                    continue;
                lo = state.guest_msi_addr_lo;
                data = state.guest_msi_data;
            }
            state.pending &= ~(UINT64_C(1) << j);
            if (guest_vec)
                *guest_vec = static_cast<uint8_t>(data & 255u);
            if (guest_dest)
                *guest_dest = static_cast<uint8_t>((lo >> 12u) & 255u);
            return true;
        }
        return false;
    }
}  // namespace syle::vm_devices

bool syle_pci_pt_bar_range_valid(const syle_pci_pt_bar_view *bar, bool (*mmio64_valid)(uint64_t, uint64_t)) {
    return bar && syle::vm_devices::pci_pt_bar_range_valid(*bar, mmio64_valid);
}

bool syle_pci_pt_bars_overlap(const syle_pci_pt_bar_view *a, const syle_pci_pt_bar_view *b) {
    return a && b && syle::vm_devices::pci_pt_bars_overlap(*a, *b);
}

bool syle_pci_pt_bar_trapped(const syle_pci_pt_bar_view *bar, unsigned index, bool has_msix, uint32_t msix_table,
                             uint32_t msix_pba, bool large_ept) {
    return !bar || syle::vm_devices::pci_pt_bar_trapped(*bar, index, has_msix, msix_table, msix_pba, large_ept);
}

void syle_pci_pt_msix_holes(unsigned index, bool has_msix, uint32_t msix_table, uint32_t msix_pba, uint16_t msix_count,
                            syle_pci_pt_mmio_hole out_holes[2]) {
    if (!out_holes)
        return;
    syle_pci_pt_mmio_hole holes[2];
    syle::vm_devices::pci_pt_msix_holes(index, has_msix, msix_table, msix_pba, msix_count, holes);
    out_holes[0] = holes[0];
    out_holes[1] = holes[1];
}

uint16_t syle_pci_pt_host_command(uint16_t guest_cmd, bool all_bars_valid) {
    return syle::vm_devices::pci_pt_host_command(guest_cmd, all_bars_valid);
}

uint32_t syle_pci_pt_vcfg_read_dword(const syle_pci_pt_vcfg_view *view, unsigned reg, void *ctx,
                                     syle_pci_pt_cfg_read_fn read_phys_dword, syle_pci_pt_cfg_read_fn read_bar_dword) {
    return view ? syle::vm_devices::pci_pt_vcfg_read_dword(*view, reg, ctx, read_phys_dword, read_bar_dword)
                : UINT32_MAX;
}

bool syle_pci_pt_cfg_access_valid(unsigned off, unsigned width) {
    return syle::vm_devices::pci_pt_cfg_access_valid(off, width);
}

void syle_pci_pt_cfg_apply_read(uint32_t current, unsigned off, unsigned width, uint64_t *rax) {
    if (rax)
        syle::vm_devices::pci_pt_cfg_apply_read(current, off, width, *rax);
}

uint32_t syle_pci_pt_cfg_merge_write(uint32_t current, unsigned off, unsigned width, uint64_t rax) {
    return syle::vm_devices::pci_pt_cfg_merge_write(current, off, width, rax);
}

bool syle_pci_pt_msix_entry_unmasked(const syle_pci_pt_irq_state *state, unsigned index) {
    return state && syle::vm_devices::pci_pt_msix_entry_unmasked(*state, index);
}

uint64_t syle_pci_pt_msix_unmasked_mask(const syle_pci_pt_irq_state *state) {
    return state ? syle::vm_devices::pci_pt_msix_unmasked_mask(*state) : 0;
}

bool syle_pci_pt_msi_active(const syle_pci_pt_irq_state *state) {
    return state && syle::vm_devices::pci_pt_msi_active(*state);
}

bool syle_pci_pt_vcfg_write_irq(syle_pci_pt_irq_state *state, unsigned reg, uint32_t val, bool *clear_host_pending) {
    bool clear = false;
    const bool handled = state && syle::vm_devices::pci_pt_vcfg_write_irq(*state, reg, val, clear);
    if (clear_host_pending)
        *clear_host_pending = clear;
    return handled;
}

bool syle_pci_pt_msix_mmio_access(syle_pci_pt_irq_state *state, unsigned bar, uint64_t offset, unsigned width,
                                  bool write, uint64_t *value, void *pba_ctx, syle_pci_pt_read_pba_fn read_hw_pba,
                                  uint64_t host_irq_bits, bool *handled, bool *sync_needed) {
    bool h = false;
    bool s = false;
    uint64_t v = value ? *value : 0;
    const bool ok = state && value &&
                    syle::vm_devices::pci_pt_msix_mmio_access(*state, bar, offset, width, write, v, pba_ctx,
                                                              read_hw_pba, host_irq_bits, h, s);
    if (value && !write)
        *value = v;
    if (handled)
        *handled = h;
    if (sync_needed)
        *sync_needed = s;
    return ok;
}

bool syle_pci_pt_take_pending_irq(syle_pci_pt_irq_state *state, uint64_t newly_latched_bits, uint8_t *guest_vec,
                                  uint8_t *guest_dest) {
    return state && syle::vm_devices::pci_pt_take_pending_irq(*state, newly_latched_bits, guest_vec, guest_dest);
}
