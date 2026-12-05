#include "pci_pt_mapping.hpp"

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
    }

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

    bool pci_pt_bar_range_valid(const syle_pci_pt_bar_view &bar,
                                bool (*mmio64_valid)(uint64_t, uint64_t)) noexcept {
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

    bool pci_pt_bar_trapped(const syle_pci_pt_bar_view &bar, unsigned index, bool has_msix,
                            uint32_t msix_table, uint32_t msix_pba, bool large_ept) noexcept {
        const bool msix = has_msix && (index == msix_bar_index(msix_table) || index == msix_bar_index(msix_pba));
        // Sub-page BARs cannot expose unrelated host registers. Large MSI-X BARs still use forwarding.
        return bar.size < page_bytes || (bar.host & (page_bytes - 1)) ||
               (bar.size > large_page_bytes && (!large_ept || msix || (bar.host & (large_page_bytes - 1))));
    }

    void pci_pt_msix_holes(unsigned index, bool has_msix, uint32_t msix_table, uint32_t msix_pba,
                           uint16_t msix_count, syle_pci_pt_mmio_hole (&out_holes)[2]) noexcept {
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

}  // namespace syle::vm_devices

bool syle_pci_pt_bar_range_valid(const syle_pci_pt_bar_view *bar, bool (*mmio64_valid)(uint64_t, uint64_t)) {
    return bar && syle::vm_devices::pci_pt_bar_range_valid(*bar, mmio64_valid);
}

bool syle_pci_pt_bars_overlap(const syle_pci_pt_bar_view *a, const syle_pci_pt_bar_view *b) {
    return a && b && syle::vm_devices::pci_pt_bars_overlap(*a, *b);
}

bool syle_pci_pt_bar_trapped(const syle_pci_pt_bar_view *bar, unsigned index, bool has_msix,
                            uint32_t msix_table, uint32_t msix_pba, bool large_ept) {
    return !bar || syle::vm_devices::pci_pt_bar_trapped(*bar, index, has_msix, msix_table, msix_pba, large_ept);
}

void syle_pci_pt_msix_holes(unsigned index, bool has_msix, uint32_t msix_table, uint32_t msix_pba,
                           uint16_t msix_count, syle_pci_pt_mmio_hole out_holes[2]) {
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
                                    syle_pci_pt_cfg_read_fn read_phys_dword,
                                    syle_pci_pt_cfg_read_fn read_bar_dword) {
    return view ? syle::vm_devices::pci_pt_vcfg_read_dword(*view, reg, ctx, read_phys_dword, read_bar_dword) : UINT32_MAX;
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
