#include "../vm/devices/pci_pt_mapping.hpp"

#include <cassert>

using namespace syle::vm_devices;

int main() {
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
