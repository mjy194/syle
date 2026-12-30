#include "../devices/pci/function.hpp"
#include "../devices/pci/reset.hpp"
#include "../devices/pci/diagnostics.hpp"
#include <cassert>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>

int main() {
    using namespace krnl::pci;
    const iommu_ops iommu{
        nullptr,
        [](void *, uint16_t, uint64_t, uint64_t, uint64_t, unsigned) noexcept { return true; },
        [](void *, uint16_t, uint64_t, uint64_t) noexcept { return true; },
        [](void *, uint16_t) noexcept { return true; },
    };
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
    msix_layout out{};
    assert(validate_msix(15, 0x02, 0x100, sizes, mapped, 8, 3, out));
    assert(out.phys_count == 16u && out.irq_count == 3u && out.table_reg == 0x02u && out.pba_reg == 0x100u);
    assert(!validate_msix(15, 0, 0xf8, sizes, mapped, 8, 3, out)); // Same BAR, overlap.
    assert(!validate_msix(15, 0xfa, 0, sizes, mapped, 8, 3, out)); // Table exceeds BAR.
    assert(!validate_msix(15, 0, 0x100, sizes, mapped, 8, 0, out)); // No IRQ budget.
    assert(!validate_msix(15, 0, 0x101, sizes, mapped, 8, 3, out)); // Missing BAR mapping.
    assert(out.phys_count == 16u && out.irq_count == 3u && out.table_reg == 0x02u && out.pba_reg == 0x100u);
    assert(validate_msix(15, 0, 0x100, sizes, mapped, 8, 128, out)); // Adjacent, not overlapped.
    assert(out.irq_count == 8u);

    mmio_obs obs{};
    obs.is_nvme = true;
    observe_mmio(obs, 0, 0, 8, false, 0x123456789abcdef0ull);
    assert(obs.nvme_seen == 3u && obs.nvme_values[0] == 0x9abcdef0u && obs.nvme_values[1] == 0x12345678u);
    observe_mmio(obs, 0, UINT64_MAX, 8, false, 0);
    assert(obs.nvme_seen == 3u && obs.mmio_reads == 2u);
    unsigned count = 0;
    const auto *offsets = nvme_observed_offsets(&count);
    assert(count == kNvmeObsCount && offsets[0] == 0u && offsets[count - 1] == 0x34u);

    // Mask, prepare, sync (MSI-X & MSI), and quiesce contracts.
    struct qdevice {
        uint32_t dwords[64]{};
        bool refuse_mask_restore{};
    } qcfg{};
    const pci_cfg_ops qops{
        &qcfg,
        [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off) noexcept -> uint32_t {
            auto value = static_cast<qdevice *>(ctx)->dwords[off / 4u];
            return off == 0x10 && value == UINT32_MAX ? 0xfffff000u : value;
        },
        [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off, uint32_t v) noexcept {
            if (off > 0x10u && off <= 0x24u && v == UINT32_MAX) return;
            if (off == 0x60 && static_cast<qdevice *>(ctx)->refuse_mask_restore) return;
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
    qcfg.dwords[4] = 0xfe000000;
    function irq;
    const pci_bdf id{0, 0, 1, 0};
    assert(irq.acquire(id, qops) == status::ok);
    assert(irq.quiesce());
    assert((qcfg.dwords[0x50 / 4] & (1u << 16)) == 0);
    assert((qcfg.dwords[0x60 / 4] & (0xc000u << 16)) == (0x4000u << 16));

    uint32_t msix_tbl[16]{};
    msix_tbl[0] = 0xabcd;
    msix_tbl[1] = 0x1234;
    msix_tbl[2] = 0x3456;
    msix_tbl[7] = 1;
    uint32_t original[16];
    std::memcpy(original, msix_tbl, sizeof(original));
    probed_bar irq_bars[6]{};
    assert(irq.probe_bars(irq_bars));
    assert(!irq.prepare_msix(msix_tbl, {0, 0x100, 4, 5}));
    assert(irq.prepare_msix(msix_tbl, {0, 0x100, 4, 2}));
    assert(irq.dma().bind(iommu, 0, 0x100000, 4096, 3) == status::ok);
    for (unsigned i = 0; i < 4u; ++i)
        assert(msix_tbl[4u * i + 3u] == 1u);

    assert(irq.sync_interrupts(3, 0x50, 2, 2, 0x8000, false));
    assert(msix_tbl[0] == 0xfee03000u && msix_tbl[2] == 0x50u && msix_tbl[3] == 1u);
    assert(msix_tbl[4] == 0xfee03000u && msix_tbl[6] == 0x51u && msix_tbl[7] == 0u);
    assert(((qcfg.dwords[0x60 / 4] >> 16) & 0xffffu) == 0x8003u);

    // Reducing the IRQ budget masks trailing entries. Exceeding it must fail before any write.
    assert(irq.sync_interrupts(3, 0x50, 1, 1, 0x8000, false));
    assert(msix_tbl[3] == 0u && msix_tbl[7] == 1u && msix_tbl[11] == 1u && msix_tbl[15] == 1u);
    assert(((qcfg.dwords[0x60 / 4] >> 16) & 0x7ffu) == 3u);
    assert(!irq.sync_interrupts(3, 0x60, 9, 0xf, 0x8000, false));
    assert(msix_tbl[2] == 0x50u && msix_tbl[6] == 0x51u && msix_tbl[10] != 0x62u);
    assert(irq.sync_interrupts(3, 0x70, 0, 0xf, 0x8000, false));
    assert(msix_tbl[3] == 1u && msix_tbl[7] == 1u && msix_tbl[11] == 1u && msix_tbl[15] == 1u);
    assert(((qcfg.dwords[0x60 / 4] >> 16) & 0x7ffu) == 3u);
    assert(irq.sync_interrupts(5, 0x54, 1, 0, 0, true));
    assert(qcfg.dwords[0x54 / 4] == 0xfee05000u && qcfg.dwords[0x58 / 4] == 0u);
    assert((qcfg.dwords[0x5c / 4] & 0xffffu) == 0x54u);
    assert((qcfg.dwords[0x50 / 4] & (1u << 16)) != 0);

    assert(quiesce_device(qops, 0, 1, 0, 0x50u, 0x60u, 8u));
    assert((qcfg.dwords[1] & 0xffffu) == 0x402u);
    qcfg.dwords[0x78 / 4] = 0x00200000u; // Device Status at 0x70+10: TP=1
    assert(!quiesce_device(qops, 0, 1, 0, 0x50u, 0x60u, 4u));
    assert(!irq.quiesce(4));
    qcfg.dwords[0x78 / 4] = 0;
    assert(irq.quiesce() && irq.dma().drain() && irq.restore());
    assert(std::memcmp(original, msix_tbl, sizeof(original)) == 0);
    assert(qcfg.dwords[0x50 / 4] == 0x00816005 && qcfg.dwords[0x60 / 4] == 0x80037011);

    // BAR probing + save/restore + status formatting contracts.
    struct bdevice {
        uint32_t dwords[64]{};
        uint32_t masks[6]{};
        bool reject_restore{};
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
            if (off == 0x10 && v != UINT32_MAX && static_cast<bdevice *>(ctx)->reject_restore)
                return;
            static_cast<bdevice *>(ctx)->dwords[off / 4u] = v;
        },
        [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off, uint16_t v) noexcept {
            auto &w = static_cast<bdevice *>(ctx)->dwords[off / 4u];
            const unsigned shift = (off & 2u) * 8u;
            w = (w & ~(0xffffu << shift)) | (static_cast<uint32_t>(v) << shift);
        },
    };
    probed_bar probed[6]{};
    function pt;
    assert(pt.acquire({1, 0, 2, 0}, bops) == status::unsupported);
    assert(pt.acquire(id, bops) == status::ok && pt.quiesce());
    assert(pt.probe_bars(probed));
    assert(probed[0].host == 0x180000000ull && probed[0].size == 0x4000u && probed[0].wide && !probed[0].io);
    assert(probed[1].high);
    assert(probed[2].host == 0xc000u && probed[2].size == 0x20u && probed[2].io);
    assert(bcfg.dwords[0x10 / 4] == 0x80000004u && bcfg.dwords[0x14 / 4] == 0x00000001u);

    assert(pt.restore() && bcfg.dwords[1] == 0x00100007u);
    assert(pt.acquire(id, bops) == status::ok && pt.quiesce());
    bcfg.reject_restore = true;
    assert(!pt.probe_bars(probed) && !pt.restore() && pt.held());
    assert(!pt.quiesce());
    assert(!(bcfg.dwords[1] & 7u));
    bcfg.reject_restore = false;
    assert(pt.restore() && !pt.held());
    assert(bcfg.dwords[4] == 0x80000004 && bcfg.dwords[5] == 1 && bcfg.dwords[1] == 0x00100007);
    // Cross-device overlap callback and incomplete ops table reject while preserving out_bars.
    auto always_overlap = [](void *, bool, uint64_t, uint64_t) noexcept -> bool { return true; };
    assert(pt.acquire(id, bops) == status::ok && pt.quiesce());
    assert(!pt.probe_bars(probed, always_overlap) && pt.restore());
    assert(probed[0].host == 0x180000000ull && probed[2].host == 0xc000u);
    const pci_cfg_ops no_read{&bcfg, nullptr, bops.write32, bops.write16};
    const pci_cfg_ops no_write{&bcfg, bops.read32, nullptr, bops.write16};
    assert(pt.acquire(id, no_read) == status::invalid_arg);
    assert(pt.acquire(id, no_write) == status::invalid_arg);
    assert(probed[0].host == 0x180000000ull && probed[0].size == 0x4000u && probed[2].host == 0xc000u);

    // Save/restore preserves W1C PME status bit.
    qcfg.dwords[1] = 0x00100007u;
    qcfg.dwords[0x34 / 4] = 0x50u;
    qcfg.dwords[0x50 / 4] = 0x00816005u;
    qcfg.dwords[0x60 / 4] = 0x80037011u;
    qcfg.dwords[0x70 / 4] = 0x00000001u; // PM cap at 0x70
    qcfg.dwords[0x74 / 4] = 0x00008103u; // PME status bit 15 set
    assert(pt.acquire(id, qops) == status::ok && pt.quiesce());
    qcfg.dwords[1] = 0x00100400u;
    qcfg.dwords[0x74 / 4] = 0u;
    assert(pt.restore());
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
        mcfg.dwords[0x34/4] = 0x50;
        mcfg.dwords[4] = 0xfe000000;
        assert(pt.acquire(id, mops) == status::ok && pt.quiesce() && pt.probe_bars(probed));
        assert(pt.dma().bind(iommu, 0, 0x100000, 4096, 3) == status::ok);
        assert(pt.sync_interrupts(3, 0x70, 1, 0, 0, true));
        assert(mcfg.dwords[0x54 / 4] == 0xfee03000u);
        assert(mcfg.dwords[0x58 / 4] == 0u);
        assert((mcfg.dwords[0x5c / 4] & 0xffffu) == 0x0070u);
        assert(mcfg.dwords[0x60 / 4] == 0u);
        assert(pt.quiesce() && pt.dma().drain());
        mcfg.refuse_mask_restore = true;
        assert(!pt.restore() && pt.held() && !(mcfg.dwords[1] & 4u));
        assert(!(mcfg.dwords[0x50/4] & (1u << 16)));
        assert(pt.dma().bind(iommu, 0, 0x100000, 4096, 3) == status::invalid_state);
        mcfg.refuse_mask_restore = false;
        assert(pt.restore());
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
        mcfg.dwords[0x34/4] = 0x50;
        mcfg.dwords[4] = 0xfe000000;
        assert(pt.acquire(id, mops) == status::ok && pt.quiesce() && pt.probe_bars(probed));
        assert(pt.dma().bind(iommu, 0, 0x100000, 4096, 3) == status::ok);
        assert(pt.sync_interrupts(1, 0x62, 1, 0, 0, true));
        assert(mcfg.dwords[0x54 / 4] == 0xfee01000u);
        assert((mcfg.dwords[0x58 / 4] & 0xffffu) == 0x0062u);
        assert(mcfg.dwords[0x5c / 4] == 0u);
        assert(pt.quiesce() && pt.dma().drain() && pt.restore());
        assert((mcfg.dwords[0x50 / 4] >> 16) == 0x0101u);
        assert(mcfg.dwords[0x54 / 4] == 0xfee02000u);
        assert((mcfg.dwords[0x58 / 4] & 0xffffu) == 0x0066u);
        assert(mcfg.dwords[0x5c / 4] == 0x00000005u);
    }

    // Verify restore_cfg writes managed registers in exact reverse order of save_cfg:
    // PMCSR (0x74) -> MSI-X ctl (0x62) -> MSI (disable 0x52, addr/data/mask, ctl 0x52) -> Command (0x04).
    {
        struct order_dev {
            uint32_t dwords[64]{};
            uint8_t log[32]{};
            unsigned log_count{};
            bool record{};
        } odev{};
        const pci_cfg_ops oops{
            &odev,
            [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off) noexcept -> uint32_t {
                return static_cast<order_dev *>(ctx)->dwords[off / 4u];
            },
            [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off, uint32_t v) noexcept {
                auto &d = *static_cast<order_dev *>(ctx);
                if (d.record && d.log_count < 32u)
                    d.log[d.log_count++] = off;
                d.dwords[off / 4u] = v;
            },
            [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off, uint16_t v) noexcept {
                auto &d = *static_cast<order_dev *>(ctx);
                if (d.record && d.log_count < 32u)
                    d.log[d.log_count++] = off;
                auto &w = d.dwords[off / 4u];
                const unsigned shift = (off & 2u) * 8u;
                w = (w & ~(0xffffu << shift)) | (static_cast<uint32_t>(v) << shift);
            },
        };
        odev.dwords[0x00 / 4] = 0x12348086u;
        odev.dwords[0x04 / 4] = 0x00100007u;  // CapList + IO/MEM/BME
        odev.dwords[0x34 / 4] = 0x50u;
        odev.dwords[0x50 / 4] = 0x01816005u;  // 64-bit MSI + per-vector mask + enabled, next=0x60
        odev.dwords[0x54 / 4] = 0xfee01000u;
        odev.dwords[0x58 / 4] = 0x00000001u;
        odev.dwords[0x5c / 4] = 0x00000044u;
        odev.dwords[0x60 / 4] = 0x00000003u;  // MSI mask at 0x50+16 = 0x60? No, move MSI-X to 0x68!
        odev.dwords[0x50 / 4] = 0x01816805u;  // next=0x68
        odev.dwords[0x68 / 4] = 0x80037411u;  // MSI-X cap at 0x68, next=0x74
        odev.dwords[0x74 / 4] = 0x00000001u;  // PM cap at 0x74, next=0
        odev.dwords[0x78 / 4] = 0x00000100u;  // PMCSR at 0x78
        assert(pt.acquire(id, oops) == status::ok);
        assert(pt.pm_cap() == 0x74u);
        assert(pt.quiesce());
        odev.dwords[0x78 / 4] = 0x00000003u;  // Mutate PMCSR
        odev.record = true;
        assert(pt.restore());
        // Expected exact reverse order:
        // 0: 0x78 (PMCSR)
        // 1: 0x6a (MSI-X ctl)
        // 2: 0x52 (MSI disable)
        // 3: 0x54 (MSI addr_lo)
        // 4: 0x58 (MSI addr_hi)
        // 5: 0x5c (MSI data)
        // 6: 0x60 (MSI mask)
        // 7: 0x52 (MSI ctl restore)
        // 8: 0x04 (Command)
        assert(odev.log_count == 9u);
        const uint8_t expected[9] = {0x78u, 0x6au, 0x52u, 0x54u, 0x58u, 0x5cu, 0x60u, 0x52u, 0x04u};
        for (unsigned i = 0u; i < 9u; ++i)
            assert(odev.log[i] == expected[i]);
    }

    // Status formatting invokes callbacks cleanly.
    static unsigned text_calls = 0, hex_calls = 0;
    text_calls = 0; hex_calls = 0;
    status_snapshot snap{};
    snap.slot = 1u; snap.bdf = 0x0100u; snap.irq_count = 2u; snap.obs = &obs;
    format_device_status(snap, [](const char *) { ++text_calls; }, [](uint64_t) { ++hex_calls; });
    assert(text_calls > 15u && hex_calls > 15u);

    // Fail-closed msix_table destructor guard: restored succeeds; active/mapped traps.
    {
        alignas(16) uint32_t table_mem[16]{};
        msix_layout layout{};
        layout.phys_count = 2u;
        layout.irq_count = 2u;
        {
            msix_table clean_tbl{};
            assert(clean_tbl.prepare(table_mem, layout));
            assert(clean_tbl.restore());
        }
        std::fflush(nullptr);
        const pid_t pid = ::fork();
        assert(pid >= 0);
        if (pid == 0) {
            {
                msix_table dirty_tbl{};
                assert(dirty_tbl.prepare(table_mem, layout));
            }
            ::_exit(0);  // unreachable if destructor traps
        }
        int st = 0;
        assert(::waitpid(pid, &st, 0) == pid);
        assert(WIFSIGNALED(st) && (WTERMSIG(st) == SIGILL || WTERMSIG(st) == SIGTRAP));
    }
    return 0;
}
