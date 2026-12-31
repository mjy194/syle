// Exercise the private production root coordinator with link-time VT-d substitutes.
#define SYLE_PLATFORM_IOMMU_BDF 0xa5deu
#include "../../hvpp/mach/host_pci_vtd.cpp"
#include <cassert>

namespace syle::mach::detail_rt {
    constinit host_runtime g_host{};
}

namespace krnl::cpu {
    static uint32_t g_test_bsp_apic_id{};
    core bsp() noexcept { return core{0u}; }
    uint32_t core::apic_id() const noexcept { return g_test_bsp_apic_id; }
    namespace irq {
        static unsigned acknowledgements{};
        void eoi() noexcept { ++acknowledgements; }
        bool reg(uint8_t, void (*)()) noexcept { return true; }
    }
}

namespace krnl::dev::pci {
    uint32_t cfg_rd32(bdf, uint16_t) noexcept { return 0xffffffffu; }
    void cfg_wr32(bdf, uint16_t, uint32_t) noexcept {}
    void cfg_wr16(bdf, uint16_t, uint16_t) noexcept {}
}

static unsigned members{};
static bool dma_ready{}, fail_enable{}, fail_disable{};
namespace krnl::mem::dma {
    bool supported(bdf dev) noexcept {
        assert(dev.bus == 0xa5 && dev.dev == 27 && dev.fn == 6);
        return dma_ready;
    }
    bool active() noexcept { return members != 0; }
    bool disable() noexcept {
        if (fail_disable) return false;
        members = 0;
        return true;
    }
    bool enable(const bdf *devices, uint32_t count, const range *ranges, size_t n) noexcept {
        assert(!members && count && n == 1 && ranges[0].cnt == 512);
        for (uint32_t i = 0; i < count; ++i) members |= 1u << devices[i].dev;
        return !fail_enable; // A failed install can still own the root.
    }
    bool flush(uint16_t) noexcept { return true; }
}  // namespace krnl::mem::dma

namespace {
    struct fake_pci_dev {
            uint32_t regs[64]{};
            uint32_t bar0_mask{0xfffff000u};
            bool probing_bar0{};
            uint32_t iommu_maps{};
            uint32_t iommu_unmaps{};
            uint32_t iommu_flushes{};
            uint32_t fail_flushes{};
            uint32_t fail_unmaps{};
    };

    void test_dma_lifetime() {
        // The platform selection alone does not establish hardware support.
        using syle::mach::detail_rt::krnl_host_has_iommu;
        assert(!krnl_host_has_iommu());
        dma_ready = true;
        assert(krnl_host_has_iommu() && !krnl::mem::dma::active());
        fake_pci_dev dev{};
        dev.regs[0x00 / 4] = 0x12348086u;  // Vendor/Device
        dev.regs[0x04 / 4] = 0x00100006u;  // Command (MEM+BM) + Status (CapList)
        dev.regs[0x10 / 4] = 0xfe000000u;  // BAR0 32-bit MMIO (4 KiB)
        dev.regs[0x34 / 4] = 0x40u;        // Cap pointer -> 0x40
        dev.regs[0x40 / 4] = 0x00005005u;  // MSI cap (id=0x05, next=0x50)
        dev.regs[0x50 / 4] = 0x00030011u;  // MSI-X cap (id=0x11, next=0x00, table size = 3 + 1 = 4)

        krnl::pci::pci_cfg_ops cfg{};
        cfg.ctx = &dev;
        cfg.read32 = [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off) noexcept -> uint32_t {
            auto *d = static_cast<fake_pci_dev *>(ctx);
            if (off == 0x10u && d->probing_bar0)
                return d->bar0_mask;
            return d->regs[off / 4u];
        };
        cfg.write32 = [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off, uint32_t val) noexcept {
            auto *d = static_cast<fake_pci_dev *>(ctx);
            if (off == 0x10u) {
                if (val == 0xffffffffu) {
                    d->probing_bar0 = true;
                } else {
                    d->probing_bar0 = false;
                    d->regs[off / 4u] = val;
                }
                return;
            }
            if (off >= 0x14u && off <= 0x24u)
                return;  // Unimplemented BAR1..BAR5 remain hardwired to 0.
            d->regs[off / 4u] = val;
        };
        cfg.write16 = [](void *ctx, uint8_t, uint8_t, uint8_t, uint8_t off, uint16_t val) noexcept {
            auto *d = static_cast<fake_pci_dev *>(ctx);
            const uint32_t shift = (off & 2u) * 8u;
            uint32_t r = d->regs[off / 4u];
            r = (r & ~(0xffffu << shift)) | (static_cast<uint32_t>(val) << shift);
            d->regs[off / 4u] = r;
        };

        krnl::pci::iommu_ops iommu{};
        iommu.ctx = &dev;
        iommu.map_dma = [](void *ctx, uint16_t, uint64_t, uint64_t, uint64_t, unsigned) noexcept {
            ++static_cast<fake_pci_dev *>(ctx)->iommu_maps;
            return true;
        };
        iommu.unmap_dma = [](void *ctx, uint16_t, uint64_t, uint64_t) noexcept {
            auto *d = static_cast<fake_pci_dev *>(ctx);
            ++d->iommu_unmaps;
            if (d->fail_unmaps > 0) {
                --d->fail_unmaps;
                return false;
            }
            return true;
        };
        iommu.flush_iotlb = [](void *ctx, uint16_t) noexcept {
            auto *d = static_cast<fake_pci_dev *>(ctx);
            ++d->iommu_flushes;
            if (d->fail_flushes > 0) {
                --d->fail_flushes;
                return false;
            }
            return true;
        };

        krnl::pci::function pt{};
        // Invalid BDF must be rejected.
        assert(pt.acquire({0u, 1u, 32u, 0u}, cfg) == krnl::pci::status::invalid_arg);
        assert(pt.acquire({0u, 1u, 2u, 8u}, cfg) == krnl::pci::status::invalid_arg);
        assert(pt.acquire({1u, 1u, 2u, 0u}, cfg) == krnl::pci::status::unsupported);

        const krnl::pci::pci_bdf bdf{0u, 1u, 2u, 0u};
        assert(pt.acquire(bdf, cfg) == krnl::pci::status::ok);
        assert(pt.held());
        assert(pt.msi_cap() == 0x40u && pt.msix_cap() == 0x50u);
        assert((pt.msix_control() & 0x7ffu) == 3);
        auto &dma = pt.dma();
        assert(dma.bind(iommu, 0, 0x1000000u, 0x1000, 3) == krnl::pci::status::invalid_state);
        assert(pt.quiesce(10));
        krnl::pci::probed_bar bars[6]{};
        assert(pt.probe_bars(bars));
        assert(!bars[0].io && bars[0].host == 0xfe000000ull && bars[0].size == 0x1000ull);
        uint32_t msix_table[16]{};
        assert(pt.prepare_msix(msix_table, {0, 0x100, 4, 4}));
        // Unaligned DMA mapping must be rejected.
        assert(dma.bind(iommu, 0x100u, 0x1000000u, 0x2000u, 0x3u) == krnl::pci::status::invalid_arg);

        // Failure retention when DMA publication fails.
        // Case A: rollback unmap + rollback flush both succeed -> clean drop (count stays 0).
        dev.fail_flushes = 1u;
        assert(dma.bind(iommu, 0x800000u, 0x3000000u, 0x10000u, 0x3u) == krnl::pci::status::hw_fault);
        assert(!dma.bound() && dma.count() == 0u);

        // Case B: flush fails and rollback unmap also fails -> retain ownership and quarantine device!
        dev.fail_flushes = 1u;
        dev.fail_unmaps = 1u;
        assert(dma.bind(iommu, 0x800000u, 0x3000000u, 0x10000u, 0x3u) == krnl::pci::status::hw_fault);
        assert(dma.bound() && dma.quarantined() && dma.count() == 1u);
        assert(dma.bind(iommu, 0x900000u, 0x4000000u, 0x10000u, 0x3u) == krnl::pci::status::invalid_state);
        assert(!pt.sync_interrupts(0, 0x40u, 1, 1, 0x8000, false));
        assert(msix_table[3] == 1u && !pt.restore());
        assert(pt.quiesce(10));
        assert(dma.unbind(0x800000u, 0x10000u) == krnl::pci::status::ok);
        assert(!dma.bound() && !dma.quarantined() && dma.count() == 0u);

        // Case C: flush fails, rollback unmap succeeds, rollback flush ALSO fails -> quarantine with unmapped=true!
        dev.fail_flushes = 2u;
        assert(dma.bind(iommu, 0x800000u, 0x3000000u, 0x10000u, 0x3u) == krnl::pci::status::hw_fault);
        assert(dma.bound() && dma.quarantined() && dma.count() == 1u);
        assert(dma.bind(iommu, 0x900000u, 0x4000000u, 0x10000u, 0x3u) == krnl::pci::status::invalid_state);
        const uint32_t unmaps_before = dev.iommu_unmaps;
        assert(dma.unbind(0x800000u, 0x10000u) == krnl::pci::status::ok);
        assert(dev.iommu_unmaps == unmaps_before);  // Did not double-call unmap_dma!
        assert(!dma.bound() && !dma.quarantined() && dma.count() == 0u);

        // Multi-range DMA mappings, overlap rejection, and busy re-probe guard.
        assert(dma.bind(iommu, 0x0u, 0x1000000u, 0x200000u, 0x3u) == krnl::pci::status::ok);
        assert(dma.bind(iommu, 0x100000u, 0x2000000u, 0x100000u, 0x3u) == krnl::pci::status::busy);
        assert(dma.bind(iommu, 0x400000u, 0x2000000u, 0x100000u, 0x3u) == krnl::pci::status::ok);
        assert(dma.bound() && dma.count() == 2u);
        assert(pt.acquire(bdf, cfg) == krnl::pci::status::busy);

        // MSI-X bounds validation.
        assert(pt.sync_interrupts(0, 0x40u, 2, 2, 0x8000, false));
        assert(msix_table[4] == 0xfee00000u && msix_table[5] == 0u && msix_table[6] == 0x41u && msix_table[7] == 0u);
        assert(!pt.sync_interrupts(0, 0x40u, 5, 2, 0x8000, false));
        assert(pt.quiesce());

        // Unbinding an unmapped range is rejected; unbinding both active ranges clears iommu_bound.
        assert(dma.unbind(0x900000u, 0x1000u) == krnl::pci::status::invalid_arg);
        assert(dma.unbind(0x0u, 0x200000u) == krnl::pci::status::ok);
        assert(dma.bound() && dma.count() == 1u);

        // Simulate IOTLB flush failure on unbind: quarantine device and retry must NOT double-call unmap_dma.
        dev.fail_flushes = 1u;
        const uint32_t unmaps_before_retry = dev.iommu_unmaps;
        assert(dma.unbind(0x400000u, 0x100000u) == krnl::pci::status::hw_fault);
        assert(dma.bound() && dma.quarantined() && dma.count() == 1u);
        assert(dma.bind(iommu, 0x900000u, 0x4000000u, 0x10000u, 0x3u) == krnl::pci::status::invalid_state);
        assert(!pt.sync_interrupts(0, 0x40u, 1, 1, 0x8000, false));
        assert(dev.iommu_unmaps == unmaps_before_retry + 1u);
        assert(dma.unbind(0x400000u, 0x100000u) == krnl::pci::status::ok);
        assert(!dma.bound() && !dma.quarantined() && dma.count() == 0u);
        assert(dev.iommu_unmaps == unmaps_before_retry + 1u);


        // Fill all slots. Retain both kinds of failed revocation at once.
        constexpr auto capacity = krnl::pci::dma_mappings::capacity;
        constexpr uint64_t page = 4096u;
        for (unsigned round = 0; round < 8; ++round) {
            for (size_t i = 0; i < capacity; ++i)
                assert(dma.bind(iommu, i * page, 0x100000 + i * page, page, 3) == krnl::pci::status::ok);
            assert(dma.bind(iommu, capacity * page, 0x200000, page, 3) == krnl::pci::status::no_memory);
            dev.fail_unmaps = 1;
            assert(dma.unbind(3 * page, page) == krnl::pci::status::hw_fault);
            dev.fail_flushes = 1;
            assert(dma.unbind(8 * page, page) == krnl::pci::status::hw_fault);
            assert(dma.count() == capacity && dma.mapped_count() == capacity - 1);
            assert(!pt.restore() && !pt.sync_interrupts(0, 0x40, 1, 1, 0x8000, false));
            const auto cmd = dev.regs[1];
            pt.write16(4, 7);
            assert(dev.regs[1] == cmd);
            for (size_t i = 0; i < capacity; ++i) {
                const auto n = (i * 7) % capacity;
                if (n != 3 && n != 8)
                    assert(dma.unbind(n * page, page) == krnl::pci::status::ok);
            }
            assert(dma.count() == 2 && dma.mapped_count() == 1 && dma.quarantined());
            assert(dma.bind(iommu, 0, 0x100000, page, 3) == krnl::pci::status::invalid_state);
            const auto unmaps = dev.iommu_unmaps;
            dev.fail_flushes = 1;
            assert(!dma.drain() && dma.count() == 1 && dma.mapped_count() == 0);
            assert(dma.drain() && !dma.bound() && !dma.quarantined());
            assert(dev.iommu_unmaps == unmaps + 1);
        }
        {
            using namespace syle::mach::detail_rt;
            umach_kernel_runtime rt_a{}, rt_b{};
            rt_a.index = 0u;
            rt_b.index = 1u;
            auto &a = rt_a.pci_slots[0], &b = rt_a.pci_slots[1];
            krnl::pci::function peer;
            auto other = dev;
            auto other_cfg = cfg;
            other_cfg.ctx = &other;
            assert(peer.acquire({0, 1, 3, 0}, other_cfg) == krnl::pci::status::ok);
            assert(peer.quiesce() && peer.probe_bars(bars));
            a.owner = &rt_a;
            b.owner = &rt_a;
            a.hardware = &pt;
            b.hardware = &peer;
            a.hw_quiesced = b.hw_quiesced = true;
            dma_ready = true;
            uint64_t pages[512]{};
            for (unsigned i = 0; i < 512; ++i) pages[i] = 0x200000 + i * page;
            const krnl::mem::dma::range ranges[2]{{0, pages, 512}};
            fail_enable = true;
            assert(!rebuild_root(rt_a, a, true, ranges, 1) && isolation_pending(rt_a) && members == 4);
            // VM B 的 PCI 隔离状态与回滚债务必须与 VM A 完全独立。
            assert(!isolation_pending(rt_b) && !krnl_pt_has_pending_rollback(rt_b));
            fail_enable = false;
            assert(!rebuild_root(rt_a, b, true, ranges, 1) && members == 4);
            fail_disable = true;
            assert(!rebuild_root(rt_a, a, false, ranges, 0) && isolation_pending(rt_a));
            fail_disable = false;
            assert(rebuild_root(rt_a, a, false, ranges, 0) && !isolation_pending(rt_a) && !members);
            assert(rebuild_root(rt_a, a, true, ranges, 1) && members == 4);
            assert(dma.bind(iommu, 0, pages[0], 512 * page, 3) == krnl::pci::status::ok);
            a.hw_quiesced = false;
            assert(!rebuild_root(rt_a, b, true, ranges, 1) && members == 4);
            a.hw_quiesced = true;
            assert(rebuild_root(rt_a, b, true, ranges, 1) && members == 12);
            assert(peer.dma().bind(iommu, 0, pages[0], 512 * page, 3) == krnl::pci::status::ok);
            fail_enable = true;
            assert(!rebuild_root(rt_a, a, false, ranges, 1) && isolation_pending(rt_a));
            fail_enable = false;
            assert(rebuild_root(rt_a, a, false, ranges, 1) && members == 8);
            dev.fail_flushes = 1;
            assert(!dma.drain() && isolation_pending(rt_a));
            assert(rebuild_root(rt_a, b, false, ranges, 0) && !members);
            assert(peer.dma().drain() && dma.drain() && !isolation_pending(rt_a));
            assert(peer.restore());
            a.hardware = b.hardware = nullptr;
            a.owner = b.owner = nullptr;

            // 多 VM 宿主机中断向量无锁路由隔离测试：
            // 分别给 rt_a 与 rt_b 分配独立宿主机向量，验证 syle_krnl_pt_host_irq_dispatch 仅置位所属 VM 的 pt_pending_irqs。
            uint32_t base_a = 0u, base_b = 0u;
            assert(krnl_pt_alloc_host_vecs(rt_a, 0u, 2u, base_a));
            assert(krnl_pt_alloc_host_vecs(rt_b, 1u, 2u, base_b));
            assert(base_a != base_b);
            syle_krnl_pt_host_irq_dispatch(base_a + 1u);
            assert(rt_a.pt_pending_irqs == (UINT32_C(1) << (base_a + 1u)));
            assert(rt_b.pt_pending_irqs == 0u);
            syle_krnl_pt_host_irq_dispatch(base_b);
            assert(rt_a.pt_pending_irqs == (UINT32_C(1) << (base_a + 1u)));
            assert(rt_b.pt_pending_irqs == (UINT32_C(1) << base_b));
            // 释放向量后再次触发同一向量不得误投递给任何 VM，且所属 VM 的残留待投递位被清除。
            krnl_pt_free_host_vecs(rt_a, base_a, 2u);
            assert(rt_a.pt_pending_irqs == 0u);
            syle_krnl_pt_host_irq_dispatch(base_a + 1u);
            assert(rt_a.pt_pending_irqs == 0u && rt_b.pt_pending_irqs == (UINT32_C(1) << base_b));
            krnl_pt_free_host_vecs(rt_b, base_b, 2u);
            assert(rt_b.pt_pending_irqs == 0u);
        }
        // Verify kKernelPtBarMmioOps uses mmio_tx and distinguishes ok / rejected / fault.
        {
            using namespace syle::mach::detail_rt;
            assert(kKernelPtBarMmioOps.mmio_tx != nullptr && kKernelPtBarMmioOps.mmio == nullptr);
            alignas(8) uint8_t bar_mem[0x1000]{};
            bar_mem[0x900] = 0x05u;  // HW PBA pending bits 0 and 2
            umach_kernel_runtime rt_mmio{};
            pci_slot &slot = rt_mmio.pci_slots[0];
            slot.owner = &rt_mmio;
            slot.hardware = &pt;
            slot.assigned = true;
            slot.bar_host_va[0] = bar_mem;
            slot.pt.bars[0] = {UINT64_C(0xe0000000), UINT64_C(0xfe000000), 0x1000u, 0u, true, false, false, false};
            slot.pt.has_msix = true;
            slot.pt.has_msix_pba = true;
            slot.pt.msix_phys_count = 4u;
            slot.pt.msix_table_bar = 0u;
            slot.pt.msix_table_off = 0x800u;
            slot.pt.msix_pba_bar = 0u;
            slot.pt.msix_pba_off = 0x900u;

            // Not DMA-bound yet -> fault
            uint64_t v = 0u;
            assert(kKernelPtBarMmioOps.mmio_tx(&slot, UINT64_C(0xe0000010), 4u, false, v) == syle::io_status::fault);

            // Bind DMA so slot is accessible.
            assert(pt.dma().bind(iommu, 0, 0x100000, 4096, 3) == krnl::pci::status::ok);
            // Normal BAR write/read -> ok
            v = 0x12345678u;
            assert(kKernelPtBarMmioOps.mmio_tx(&slot, UINT64_C(0xe0000010), 4u, true, v) == syle::io_status::ok);
            v = 0u;
            assert(kKernelPtBarMmioOps.mmio_tx(&slot, UINT64_C(0xe0000010), 4u, false, v) == syle::io_status::ok);
            assert(v == 0x12345678u);
            // Invalid width -> rejected (NOT fault)
            assert(kKernelPtBarMmioOps.mmio_tx(&slot, UINT64_C(0xe0000010), 3u, false, v) == syle::io_status::rejected);
            // MSI-X table hole span straddle -> rejected
            assert(kKernelPtBarMmioOps.mmio_tx(&slot, UINT64_C(0xe00007fe), 4u, true, v) == syle::io_status::rejected);
            // Read-only PBA read -> ok (reads HW PBA), write -> ok (no-op), bad width -> rejected
            v = 0u;
            assert(kKernelPtBarMmioOps.mmio_tx(&slot, UINT64_C(0xe0000900), 4u, false, v) == syle::io_status::ok);
            assert((v & 0xffu) == 0x05u);
            v = 0xffffffffu;
            assert(kKernelPtBarMmioOps.mmio_tx(&slot, UINT64_C(0xe0000900), 4u, true, v) == syle::io_status::ok);
            assert(bar_mem[0x900] == 0x05u);
            assert(kKernelPtBarMmioOps.mmio_tx(&slot, UINT64_C(0xe0000900), 1u, false, v) == syle::io_status::rejected);

            assert(pt.dma().drain());
            slot.hardware = nullptr;
            slot.owner = nullptr;
            slot.assigned = false;
        }
        assert(pt.restore());
        assert(pt.acquire(bdf, cfg) == krnl::pci::status::ok);
        assert(pt.quiesce() && pt.probe_bars(bars) && pt.restore());
    }
}

int main() {
    using namespace syle::mach::detail_rt;
    krnl_pt_host_lapic_eoi();
    assert(krnl::cpu::irq::acknowledgements == 1u);
    krnl::cpu::g_test_bsp_apic_id = 0x42u;
    assert(krnl_pt_host_bsp_apic_id() == 0x42u);
    test_dma_lifetime();
}
