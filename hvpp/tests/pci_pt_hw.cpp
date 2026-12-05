#include "../hv/hv.hpp"
#include "../hv/pci_pt_hw.hpp"

#include <cassert>

int main() {
    using namespace syle::pci_pt_hw;
    struct device {
        uint32_t config[64]{};
        unsigned reads{};
        unsigned writes{};
    } dev;
    const syle_pci_pt_cfg_ops ops{
        [](void *ctx, uint8_t bus, uint8_t device_id, uint8_t fn, uint8_t offset) -> uint32_t {
            auto &d = *static_cast<device *>(ctx);
            assert(bus == 4u && device_id == 6u && fn == 2u && !(offset & 3u));
            ++d.reads;
            return d.config[offset / 4u];
        },
        nullptr,
        [](void *ctx, uint8_t bus, uint8_t device_id, uint8_t fn, uint8_t offset, uint16_t value) {
            auto &d = *static_cast<device *>(ctx);
            assert(bus == 4u && device_id == 6u && fn == 2u && offset == 0x84u);
            ++d.writes;
            d.config[offset / 4u] = value;
        },
    };
    assert(!syle_pci_pt_find_cap(nullptr, &dev, 4, 6, 2, 5));
    assert(!find_cap(ops, &dev, 4, 6, 2, 5) && dev.reads == 1);
    dev.config[1] = 0x00100000u;
    dev.config[0x34 / 4] = 0x60u;
    dev.config[0x60 / 4] = 0x8005u;
    dev.config[0x80 / 4] = 1u;
    dev.config[0x84 / 4] = 0x103u; // D3 with PME enable.
    assert(syle_pci_pt_find_cap(&ops, &dev, 4, 6, 2, 5) == 0x60u);
    syle_pci_pt_wake_to_d0(&ops, &dev, 4, 6, 2);
    assert(dev.writes == 1 && dev.config[0x84 / 4] == 0x100u);
    wake_to_d0(ops, &dev, 4, 6, 2);
    assert(dev.writes == 1);
    dev.config[0x34 / 4] = 0xfcu;
    dev.config[0xfc / 4] = 1u;
    wake_to_d0(ops, &dev, 4, 6, 2);
    assert(dev.writes == 1);
    dev.config[0xfc / 4] = 0xfc01u;
    unsigned reads = dev.reads;
    assert(!find_cap(ops, &dev, 4, 6, 2, 0x11) && dev.reads - reads == 50u);
    assert(!xhci_clean_reset(nullptr, 0x1000u));

    const uint64_t sizes[6] = {4096u, 0, 256u, 0, 0, 0};
    const bool mapped[6] = {true, false, true, false, false, false};
    syle_pci_pt_msix_layout out{};
    assert(syle_pci_pt_validate_msix(15, 0x02, 0x100, sizes, mapped, 8, 3, &out));
    assert(out.phys_count == 16u && out.irq_count == 3u && out.table_reg == 0x02u && out.pba_reg == 0x100u);
    assert(!validate_msix(15, 0, 0xf8, sizes, mapped, 8, 3, out)); // Same BAR, overlap.
    assert(!validate_msix(15, 0xfa, 0, sizes, mapped, 8, 3, out)); // Table exceeds BAR.
    assert(!validate_msix(15, 0, 0x100, sizes, mapped, 8, 0, out)); // No IRQ budget.
    assert(!validate_msix(15, 0, 0x101, sizes, mapped, 8, 3, out)); // Missing BAR mapping.
    assert(out.phys_count == 16u && out.irq_count == 3u && out.table_reg == 0x02u && out.pba_reg == 0x100u);
    assert(validate_msix(15, 0, 0x100, sizes, mapped, 8, 128, out)); // Adjacent, not overlapped.
    assert(out.irq_count == 8u);

    syle_pci_pt_mmio_obs obs{};
    obs.is_nvme = true;
    observe_mmio(obs, 0, 0, 8, false, 0x123456789abcdef0ull);
    assert(obs.nvme_seen == 3u && obs.nvme_values[0] == 0x9abcdef0u && obs.nvme_values[1] == 0x12345678u);
    syle_pci_pt_observe_mmio(&obs, 0, UINT64_MAX, 8, false, 0);
    assert(obs.nvme_seen == 3u && obs.mmio_reads == 2u);
    unsigned count = 0;
    const auto *offsets = syle_pci_pt_nvme_observed_offsets(&count);
    assert(count == SYLE_PCI_PT_NVME_OBS_COUNT && offsets[0] == 0u && offsets[count - 1] == 0x34u);
}
