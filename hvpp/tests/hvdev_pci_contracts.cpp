// Standalone white-box test: compile the owner once without exposing a production test API.
#include "../hv/hvdev.cpp"

#include <cassert>

int main() {
    using syle::hvdev;
    using syle::hv_status;
    using syle::pci_bdf;
    using syle::pci_cfg_ops;
    using namespace syle::pci_pt_hw;
    struct device {
        uint32_t config[64]{};
        unsigned reads{};
        unsigned writes{};
    } dev;
    const pci_cfg_ops ops{
        &dev,
        [](void *ctx, uint8_t bus, uint8_t device_id, uint8_t fn, uint8_t offset) noexcept -> uint32_t {
            auto &d = *static_cast<device *>(ctx);
            assert(bus == 4u && device_id == 6u && fn == 2u && !(offset & 3u));
            ++d.reads;
            return d.config[offset / 4u];
        },
        nullptr,
        [](void *ctx, uint8_t bus, uint8_t device_id, uint8_t fn, uint8_t offset, uint16_t value) noexcept {
            auto &d = *static_cast<device *>(ctx);
            assert(bus == 4u && device_id == 6u && fn == 2u && offset == 0x84u);
            ++d.writes;
            d.config[offset / 4u] = value;
        },
    };
    assert(!find_cap(pci_cfg_ops{}, 4, 6, 2, 5));
    assert(!find_cap(ops, 4, 6, 2, 5) && dev.reads == 1);
    dev.config[1] = 0x00100000u;
    dev.config[0x34 / 4] = 0x60u;
    dev.config[0x60 / 4] = 0x8005u;
    dev.config[0x80 / 4] = 1u;
    dev.config[0x84 / 4] = 0x103u; // D3 with PME enable.
    assert(find_cap(ops, 4, 6, 2, 5) == 0x60u);
    wake_to_d0(ops, 4, 6, 2);
    assert(dev.writes == 1 && dev.config[0x84 / 4] == 0x100u);
    wake_to_d0(ops, 4, 6, 2);
    assert(dev.writes == 1);
    dev.config[0x34 / 4] = 0xfcu;
    dev.config[0xfc / 4] = 1u;
    wake_to_d0(ops, 4, 6, 2);
    assert(dev.writes == 1);
    dev.config[0xfc / 4] = 0xfc01u;
    unsigned reads = dev.reads;
    assert(!find_cap(ops, 4, 6, 2, 0x11) && dev.reads - reads == 50u);
    assert(!xhci_clean_reset(nullptr, 0x1000u));

    const uint64_t sizes[6] = {4096u, 0, 256u, 0, 0, 0};
    const bool mapped[6] = {true, false, true, false, false, false};
    hvdev::msix_layout out{};
    assert(hvdev::validate_msix(15, 0x02, 0x100, sizes, mapped, 8, 3, out));
    assert(out.phys_count == 16u && out.irq_count == 3u && out.table_reg == 0x02u && out.pba_reg == 0x100u);
    assert(!validate_msix(15, 0, 0xf8, sizes, mapped, 8, 3, out)); // Same BAR, overlap.
    assert(!validate_msix(15, 0xfa, 0, sizes, mapped, 8, 3, out)); // Table exceeds BAR.
    assert(!validate_msix(15, 0, 0x100, sizes, mapped, 8, 0, out)); // No IRQ budget.
    assert(!validate_msix(15, 0, 0x101, sizes, mapped, 8, 3, out)); // Missing BAR mapping.
    assert(out.phys_count == 16u && out.irq_count == 3u && out.table_reg == 0x02u && out.pba_reg == 0x100u);
    assert(validate_msix(15, 0, 0x100, sizes, mapped, 8, 128, out)); // Adjacent, not overlapped.
    assert(out.irq_count == 8u);

    hvdev::mmio_obs obs{};
    obs.is_nvme = true;
    hvdev::observe_mmio(obs, 0, 0, 8, false, 0x123456789abcdef0ull);
    assert(obs.nvme_seen == 3u && obs.nvme_values[0] == 0x9abcdef0u && obs.nvme_values[1] == 0x12345678u);
    hvdev::observe_mmio(obs, 0, UINT64_MAX, 8, false, 0);
    assert(obs.nvme_seen == 3u && obs.mmio_reads == 2u);
    unsigned count = 0;
    const auto *offsets = nvme_observed_offsets(&count);
    assert(count == hvdev::kNvmeObsCount && offsets[0] == 0u && offsets[count - 1] == 0x34u);

    // Mask, prepare, sync (MSI-X & MSI), and quiesce contracts.
    struct qdevice {
        uint32_t dwords[64]{};
    } qcfg{};
    const pci_cfg_ops qops{
        &qcfg,
        [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off) noexcept -> uint32_t {
            return static_cast<qdevice *>(ctx)->dwords[off / 4u];
        },
        [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off, uint32_t v) noexcept {
            static_cast<qdevice *>(ctx)->dwords[off / 4u] = v;
        },
        [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off, uint16_t v) noexcept {
            auto &w = static_cast<qdevice *>(ctx)->dwords[off / 4u];
            const unsigned shift = (off & 2u) * 8u;
            w = (w & ~(0xffffu << shift)) | (static_cast<uint32_t>(v) << shift);
        },
    };
    qcfg.dwords[1] = 0x00100007u; // cap list + BME/MEM/IO
    qcfg.dwords[0x34 / 4] = 0x50u;
    qcfg.dwords[0x50 / 4] = 0x00816005u; // MSI cap (64-bit, enabled), next=0x60
    qcfg.dwords[0x60 / 4] = 0x80037011u; // MSI-X cap (4 entries, enabled), next=0x70
    qcfg.dwords[0x70 / 4] = 0x00000010u; // PCIe cap at 0x70, next=0
    qcfg.dwords[0x78 / 4] = 0x00000000u; // Device Status: TP=0
    mask_interrupts(qops, 0, 1, 0, 0x50u, 0x60u);
    assert((qcfg.dwords[0x50 / 4] & (1u << 16)) == 0);
    assert((qcfg.dwords[0x60 / 4] & (0xc000u << 16)) == (0x4000u << 16));

    uint32_t msix_tbl[16]{};
    hvdev::prepare_msix(msix_tbl, 4u);
    for (unsigned i = 0; i < 4u; ++i)
        assert(msix_tbl[4u * i + 3u] == 1u);

    sync_interrupts(qops, 0, 1, 0, 0x50u, true, 0x60u, 4u, msix_tbl, 3u, 0x50u, 2u, 0x2u, 0x8000u, false);
    assert(msix_tbl[0] == 0xfee03000u && msix_tbl[2] == 0x50u && msix_tbl[3] == 1u);
    assert(msix_tbl[4] == 0xfee03000u && msix_tbl[6] == 0x51u && msix_tbl[7] == 0u);
    assert(((qcfg.dwords[0x60 / 4] >> 16) & 0xffffu) == 0x8003u);

    // Shrinking irq_count re-masks trailing physical vectors; oversized irq_count clamps to phys_msix_count.
    sync_interrupts(qops, 0, 1, 0, 0x50u, true, 0x60u, 4u, msix_tbl, 3u, 0x50u, 1u, 0x1u, 0x8000u, false);
    assert(msix_tbl[3] == 0u && msix_tbl[7] == 1u && msix_tbl[11] == 1u && msix_tbl[15] == 1u);
    assert(((qcfg.dwords[0x60 / 4] >> 16) & 0x7ffu) == 3u);
    sync_interrupts(qops, 0, 1, 0, 0x50u, true, 0x60u, 2u, msix_tbl, 3u, 0x60u, 9u, 0xfu, 0x8000u, false);
    assert(msix_tbl[2] == 0x60u && msix_tbl[6] == 0x61u && msix_tbl[10] != 0x62u);
    assert(((qcfg.dwords[0x60 / 4] >> 16) & 0x7ffu) == 1u);
    // A physical table with no currently assigned IRQs must mask every vector while retaining its size.
    qcfg.dwords[0x60 / 4] = 0x80037011u;
    sync_interrupts(qops, 0, 1, 0, 0x50u, true, 0x60u, 4u, msix_tbl, 3u, 0x70u, 0u, 0xfu, 0x8000u, false);
    assert(msix_tbl[3] == 1u && msix_tbl[7] == 1u && msix_tbl[11] == 1u && msix_tbl[15] == 1u);
    assert(((qcfg.dwords[0x60 / 4] >> 16) & 0x7ffu) == 3u);
    // A zero physical table skips MSI-X table writes and avoids control-field underflow.
    qcfg.dwords[0x60 / 4] = 0x80037011u;
    sync_interrupts(qops, 0, 1, 0, 0x50u, true, 0x60u, 0u, msix_tbl, 3u, 0x70u, 2u, 0x3u, 0x8000u, false);
    assert(((qcfg.dwords[0x60 / 4] >> 16) & 0xffffu) == 0xc003u);

    sync_interrupts(qops, 0, 1, 0, 0x50u, true, 0u, 0u, nullptr, 5u, 0x54u, 1u, 0u, 0u, true);
    assert(qcfg.dwords[0x54 / 4] == 0xfee05000u && qcfg.dwords[0x58 / 4] == 0u);
    assert((qcfg.dwords[0x5c / 4] & 0xffffu) == 0x54u);
    assert((qcfg.dwords[0x50 / 4] & (1u << 16)) != 0);

    assert(quiesce_device(qops, 0, 1, 0, 0x50u, 0x60u, 8u));
    assert((qcfg.dwords[1] & 0xffffu) == 0x402u);
    qcfg.dwords[0x78 / 4] = 0x00200000u; // Device Status at 0x70+10: TP=1
    assert(!quiesce_device(qops, 0, 1, 0, 0x50u, 0x60u, 4u));

    // BAR probing + save/restore + status formatting contracts.
    struct bdevice {
        uint32_t dwords[64]{};
        uint32_t masks[6]{};
    } bcfg{};
    bcfg.dwords[0x00 / 4] = 0x10008086u;
    bcfg.dwords[0x04 / 4] = 0x00100007u;
    bcfg.dwords[0x34 / 4] = 0x60u;
    bcfg.dwords[0x60 / 4] = 0x80030011u; // MSI-X cap (4 entries)
    bcfg.dwords[0x10 / 4] = 0x80000004u; // 64-bit MMIO BAR0
    bcfg.dwords[0x14 / 4] = 0x00000001u;
    bcfg.masks[0] = 0xffffc004u; // 16 KiB
    bcfg.masks[1] = 0xffffffffu;
    bcfg.dwords[0x18 / 4] = 0x0000c001u; // IO BAR2
    bcfg.masks[2] = 0xffffffe1u; // 32 bytes
    const pci_cfg_ops bops{
        &bcfg,
        [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off) noexcept -> uint32_t {
            auto &b = *static_cast<bdevice *>(ctx);
            if (off >= 0x10u && off <= 0x24u && b.dwords[off / 4u] == UINT32_MAX)
                return b.masks[(off - 0x10u) / 4u];
            return b.dwords[off / 4u];
        },
        [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off, uint32_t v) noexcept {
            static_cast<bdevice *>(ctx)->dwords[off / 4u] = v;
        },
        [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off, uint16_t v) noexcept {
            auto &w = static_cast<bdevice *>(ctx)->dwords[off / 4u];
            const unsigned shift = (off & 2u) * 8u;
            w = (w & ~(0xffffu << shift)) | (static_cast<uint32_t>(v) << shift);
        },
    };
    hvdev::probed_bar probed[6]{};
    assert(probe_bars(bops, 0, 2, 0, probed, nullptr, nullptr));
    assert(probed[0].host == 0x180000000ull && probed[0].size == 0x4000u && probed[0].wide && !probed[0].io);
    assert(probed[1].high);
    assert(probed[2].host == 0xc000u && probed[2].size == 0x20u && probed[2].io);
    assert(bcfg.dwords[0x10 / 4] == 0x80000004u && bcfg.dwords[0x14 / 4] == 0x00000001u);

    // hvdev::configure_msix programs high/low address, data, and final mask cleanly.
    hvdev pt_dev{};
    assert(pt_dev.attach(pci_bdf{1, 0, 2, 0}, bops) == hv_status::unsupported);
    assert(pt_dev.attach(pci_bdf{1, 0, 2, 0}, bops, 0u, 0x60u) == hv_status::unsupported);
    assert(pt_dev.probe(pci_bdf{1, 0, 2, 0}, bops) == hv_status::unsupported);
    assert(pt_dev.probe(pci_bdf{0, 0, 2, 0}, bops) == hv_status::ok);
    assert(pt_dev.configure_msix(msix_tbl, 2u, 0x00000001fee04000ull, 0x4068u, false) == hv_status::ok);
    assert(msix_tbl[8] == 0xfee04000u && msix_tbl[9] == 1u && msix_tbl[10] == 0x4068u && msix_tbl[11] == 0u);
    assert(pt_dev.configure_msix(msix_tbl, 2u, 0x00000001fee04000ull, 0x4068u, true) == hv_status::ok);
    assert(msix_tbl[11] == 1u);

    // Cross-device overlap callback and incomplete ops table reject while preserving out_bars.
    auto always_overlap = [](void *, bool, uint64_t, uint64_t) noexcept -> bool { return true; };
    assert(!probe_bars(bops, 0, 2, 0, probed, always_overlap, nullptr));
    assert(probed[0].host == 0x180000000ull && probed[2].host == 0xc000u);
    const pci_cfg_ops no_read{&bcfg, nullptr, bops.write32, bops.write16};
    const pci_cfg_ops no_write{&bcfg, bops.read32, nullptr, bops.write16};
    assert(!probe_bars(no_read, 0, 2, 0, probed, nullptr, nullptr));
    assert(!probe_bars(no_write, 0, 2, 0, probed, nullptr, nullptr));
    assert(probed[0].host == 0x180000000ull && probed[0].size == 0x4000u && probed[2].host == 0xc000u);

    // Save/restore preserves W1C PME status bit.
    qcfg.dwords[1] = 0x00100007u;
    qcfg.dwords[0x34 / 4] = 0x50u;
    qcfg.dwords[0x50 / 4] = 0x00816005u;
    qcfg.dwords[0x60 / 4] = 0x80037011u;
    qcfg.dwords[0x70 / 4] = 0x00000001u; // PM cap at 0x70
    qcfg.dwords[0x74 / 4] = 0x00008103u; // PME status bit 15 set
    hvdev::saved_cfg saved{};
    save_cfg(qops, 0, 1, 0, 0x50u, 0x60u, saved);
    qcfg.dwords[1] = 0x00100400u;
    qcfg.dwords[0x74 / 4] = 0u;
    restore_cfg(qops, 0, 1, 0, saved);
    assert((qcfg.dwords[1] & 0xffffu) == 0x0007u);
    assert((qcfg.dwords[0x74 / 4] & 0xffffu) == 0x0103u); // bit 15 cleared (W1C preserved)

    // 64-bit MSI + per-vector mask: save_cfg -> sync_interrupts -> restore_cfg restores all MSI fields.
    {
        decltype(qcfg) mcfg{};
        pci_cfg_ops mops = qops;
        mops.ctx = &mcfg;
        mcfg.dwords[1] = 0x00100007u;
        mcfg.dwords[0x50 / 4] = (0x0181u << 16) | 0x0005u;  // 64-bit + per-vector mask + enabled
        mcfg.dwords[0x54 / 4] = 0xfee01000u;                // addr_lo
        mcfg.dwords[0x58 / 4] = 0x00000002u;                // addr_hi
        mcfg.dwords[0x5c / 4] = 0x00004055u;                // data
        mcfg.dwords[0x60 / 4] = 0x0000000au;                // mask
        hvdev::saved_cfg ms{};
        save_cfg(mops, 0, 1, 0, 0x50u, 0u, ms);
        sync_interrupts(mops, 0, 1, 0, 0x50u, true, 0u, 0u, nullptr, 3u, 0x70u, 1u, 0u, 0u, true);
        assert(mcfg.dwords[0x54 / 4] == 0xfee03000u);
        assert(mcfg.dwords[0x58 / 4] == 0u);
        assert((mcfg.dwords[0x5c / 4] & 0xffffu) == 0x0070u);
        assert(mcfg.dwords[0x60 / 4] == 0u);
        restore_cfg(mops, 0, 1, 0, ms);
        assert((mcfg.dwords[0x50 / 4] >> 16) == 0x0181u);
        assert(mcfg.dwords[0x54 / 4] == 0xfee01000u);
        assert(mcfg.dwords[0x58 / 4] == 0x00000002u);
        assert((mcfg.dwords[0x5c / 4] & 0xffffu) == 0x4055u);
        assert(mcfg.dwords[0x60 / 4] == 0x0000000au);
    }

    // 32-bit MSI + per-vector mask round-trip.
    {
        decltype(qcfg) mcfg{};
        pci_cfg_ops mops = qops;
        mops.ctx = &mcfg;
        mcfg.dwords[1] = 0x00100007u;
        mcfg.dwords[0x50 / 4] = (0x0101u << 16) | 0x0005u;  // 32-bit + per-vector mask + enabled
        mcfg.dwords[0x54 / 4] = 0xfee02000u;                // addr_lo
        mcfg.dwords[0x58 / 4] = 0x00000066u;                // data
        mcfg.dwords[0x5c / 4] = 0x00000005u;                // mask
        hvdev::saved_cfg ms{};
        save_cfg(mops, 0, 1, 0, 0x50u, 0u, ms);
        sync_interrupts(mops, 0, 1, 0, 0x50u, false, 0u, 0u, nullptr, 1u, 0x62u, 1u, 0u, 0u, true);
        assert(mcfg.dwords[0x54 / 4] == 0xfee01000u);
        assert((mcfg.dwords[0x58 / 4] & 0xffffu) == 0x0062u);
        assert(mcfg.dwords[0x5c / 4] == 0u);
        restore_cfg(mops, 0, 1, 0, ms);
        assert((mcfg.dwords[0x50 / 4] >> 16) == 0x0101u);
        assert(mcfg.dwords[0x54 / 4] == 0xfee02000u);
        assert((mcfg.dwords[0x58 / 4] & 0xffffu) == 0x0066u);
        assert(mcfg.dwords[0x5c / 4] == 0x00000005u);
    }

    // Status formatting invokes callbacks cleanly.
    static unsigned text_calls = 0, hex_calls = 0;
    text_calls = 0; hex_calls = 0;
    hvdev::status_snapshot snap{};
    snap.slot = 1u; snap.bdf = 0x0100u; snap.irq_count = 2u; snap.obs = &obs;
    hvdev::format_device_status(snap, [](const char *) { ++text_calls; }, [](uint64_t) { ++hex_calls; });
    assert(text_calls > 15u && hex_calls > 15u);
    return 0;
}
