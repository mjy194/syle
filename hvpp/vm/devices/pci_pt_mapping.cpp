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
