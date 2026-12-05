#include "../vm/devices/pci_pt_mapping.hpp"

#include <cassert>

using namespace syle::vm_devices;

static void test_cfg() {
    struct reads {
        unsigned phys{};
        unsigned bar{};
        unsigned last{};
    } hits;
    const auto phys = [](void *ctx, unsigned reg) -> uint32_t {
        auto &r = *static_cast<reads *>(ctx);
        ++r.phys;
        r.last = reg;
        return 0xabcd1234u;
    };
    const auto bar = [](void *ctx, unsigned index) -> uint32_t {
        auto &r = *static_cast<reads *>(ctx);
        ++r.bar;
        r.last = index;
        return 0xfed00000u + index;
    };
    syle_pci_pt_vcfg_view view{};
    view.guest_cmd = 0x406u;
    view.guest_int_line = 0x9u;
    view.has_msi = true;
    view.has_msix = true;
    view.guest_msi_en = true;
    view.guest_msi_addr_lo = 0xfee00000u;
    view.guest_msi_addr_hi = 0x123u;
    view.guest_msi_data = 0x5au;
    view.irq_count = 8u;
    view.guest_msix_control = 0xc000u;
    view.msix_table = 0x102u;
    view.msix_pba = 0x20au;
    const auto read = [&](unsigned reg) { return syle_pci_pt_vcfg_read_dword(&view, reg, &hits, phys, bar); };
    assert(read(0) == 0xabcd1234u && hits.last == 0);
    assert(read(8) == 0xabcd1234u && hits.last == 8);
    assert(read(0x2c) == 0xabcd1234u && hits.last == 0x2c);
    assert(read(0xc) == 0xab001234u && hits.last == 0xc);
    for (unsigned i = 0; i < 6; ++i)
        assert(read(0x10 + i * 4) == 0xfed00000u + i && hits.last == i);
    assert(read(4) == 0x00100406u && read(0x3c) == 9u);
    assert(read(0x34) == 0x80u && read(0x80) == 0x00819005u);
    assert(read(0x84) == 0xfee00000u && read(0x88) == 0x123u && read(0x8c) == 0x5au);
    assert(read(0x90) == 0xc0070011u && read(0x94) == 0x102u && read(0x98) == 0x20au);
    assert(read(0x40) == 0 && read(0x9c) == 0 && read(0x11) == 0 && read(0x100) == 0);
    assert(hits.phys == 4 && hits.bar == 6);
    view.has_msi = false;
    assert(read(0x34) == 0x90u && read(0x80) == 0 && read(0x90) == 0xc0070011u);
    view.has_msi = true;
    view.has_msix = false;
    view.guest_msi_en = false;
    assert(read(0x34) == 0x80u && read(0x80) == 0x00800005u && read(0x90) == 0);
    view.has_msi = false;
    assert(read(0x34) == 0 && read(4) == 0x406u);
    assert(syle_pci_pt_vcfg_read_dword(nullptr, 0, &hits, phys, bar) == UINT32_MAX);
    assert(pci_pt_vcfg_read_dword(view, 0, nullptr, nullptr, nullptr) == 0);
    assert(pci_pt_vcfg_read_dword(view, 0x10, nullptr, nullptr, nullptr) == 0);
    assert(hits.phys == 4 && hits.bar == 6);

    constexpr uint32_t dword = 0x80ff2211u;
    constexpr uint64_t upper = 0xfedcba987654abcdu;
    for (unsigned off = 0; off <= 256; ++off) {
        for (unsigned width = 0; width <= 5; ++width) {
            const bool valid = off < 256 && (width == 1 || (width == 2 && off % 2 == 0) ||
                                             (width == 4 && off % 4 == 0));
            assert(pci_pt_cfg_access_valid(off, width) == valid);
            assert(syle_pci_pt_cfg_access_valid(off, width) == valid);
            uint64_t a = upper, b = upper;
            pci_pt_cfg_apply_read(dword, off, width, a);
            syle_pci_pt_cfg_apply_read(dword, off, width, &b);
            assert(a == b);
            const auto merged = syle_pci_pt_cfg_merge_write(dword, off, width, upper);
            assert(merged == pci_pt_cfg_merge_write(dword, off, width, upper));
            if (!valid) {
                assert(a == upper && merged == dword);
                continue;
            }
            // Independent, little-endian byte model.
            uint64_t expected_read = width == 4 ? 0u : upper;
            uint32_t expected_write = dword;
            for (unsigned i = 0; i < width; ++i) {
                const unsigned src_shift = ((off % 4) + i) * 8;
                const unsigned dst_shift = i * 8;
                expected_read &= ~(UINT64_C(0xff) << dst_shift);
                expected_read |= static_cast<uint64_t>((dword >> src_shift) & 0xffu) << dst_shift;
                expected_write &= ~(0xffu << src_shift);
                expected_write |= static_cast<uint32_t>((upper >> dst_shift) & 0xffu) << src_shift;
            }
            assert(a == expected_read && merged == expected_write);
        }
    }
    syle_pci_pt_cfg_apply_read(dword, 0, 4, nullptr);
}

int main() {
    test_cfg();
    auto high = [](uint64_t base, uint64_t size) {
        return base >= 0x800000000u && base < 0x1000000000u && size <= 0x1000000000u - base;
    };
    syle_pci_pt_bar_view bar{0x400000, 0x1000, 0x80000000, false, false, false};
    assert(pci_pt_bar_range_valid(bar, nullptr));
    bar.guest = 0xfeaff000;
    assert(syle_pci_pt_bar_range_valid(&bar, high));
    ++bar.guest;
    assert(!pci_pt_bar_range_valid(bar, high));
    bar.guest = 0x800000000u;
    assert(!pci_pt_bar_range_valid(bar, high));
    bar.wide = true;
    assert(!pci_pt_bar_range_valid(bar, nullptr) && pci_pt_bar_range_valid(bar, high));
    bar.high = true;
    assert(!pci_pt_bar_range_valid(bar, high));
    bar.high = false;
    bar.guest = UINT64_MAX - bar.size + 1;
    const auto accept = [](uint64_t, uint64_t) { return true; };
    assert(!pci_pt_bar_range_valid(bar, accept));
    bar.guest = 0xc000;
    bar.io = true;
    assert(pci_pt_bar_range_valid(bar, high));
    bar.guest = 0xd000;
    assert(pci_pt_bar_range_valid(bar, high));
    ++bar.guest;
    assert(!pci_pt_bar_range_valid(bar, high));

    bar = {0x400000, 0x1000, 0x80000000, false, false, false};
    auto other = bar;
    other.guest += bar.size;
    assert(!pci_pt_bars_overlap(bar, other));
    --other.guest;
    assert(syle_pci_pt_bars_overlap(&bar, &other) && pci_pt_bars_overlap(other, bar));
    other.io = true;
    assert(!pci_pt_bars_overlap(bar, other));
    other = {0x400000, UINT64_MAX, 1, false, false, false};
    assert(pci_pt_bars_overlap(bar, other));
    other.high = true;
    assert(!pci_pt_bars_overlap(bar, other));

    assert(!pci_pt_bar_trapped(bar, 0, true, 0, 0, false));
    bar.size /= 2;
    assert(pci_pt_bar_trapped(bar, 0, false, 0, 0, true));
    bar.size = 0x200000;
    assert(!pci_pt_bar_trapped(bar, 0, true, 0, 0, false));
    bar.size *= 2;
    assert(!pci_pt_bar_trapped(bar, 0, true, 1, 2, true));
    assert(pci_pt_bar_trapped(bar, 1, true, 1, 2, true));
    assert(pci_pt_bar_trapped(bar, 0, false, 0, 0, false));
    bar.host += 0x1000;
    assert(pci_pt_bar_trapped(bar, 0, false, 0, 0, true));
    ++bar.host;
    bar.size = 0x1000;
    assert(syle_pci_pt_bar_trapped(&bar, 0, false, 0, 0, true));

    syle_pci_pt_mmio_hole holes[2]{};
    pci_pt_msix_holes(2, true, 0x102, 0x20a, 64, holes);
    assert(holes[0].offset == 0x100 && holes[0].size == 64 * 16);
    assert(holes[1].offset == 0x208 && holes[1].size == 8);
    syle_pci_pt_msix_holes(2, true, 0x101, 0x20a, 65, holes);
    assert(!holes[0].size && holes[1].size == 16);
    syle_pci_pt_msix_holes(2, false, 0x102, 0x20a, 65, holes);
    assert(!holes[0].size && !holes[1].size);

    assert(pci_pt_host_command(0xffff, false) == 0x403);
    assert(syle_pci_pt_host_command(0xffff, true) == 0x407);
    assert(pci_pt_host_command(0, true) == 0x402);
}
