#include "host_runtime.hpp"
#include "../../krnl/devices/pci/function.hpp"
#include "../../krnl/devices/pci/diagnostics.hpp"

#include <new>

#ifdef SYLE_KERNEL
#ifndef SYLE_PLATFORM_IOMMU_BDF
#define SYLE_PLATFORM_IOMMU_BDF 0x10000u
#endif

namespace syle::mach::detail_rt {

    namespace {

        constexpr hv_status from_pci_status(krnl::pci::status st) noexcept {
            switch (st) {
                case krnl::pci::status::ok: return hv_status::ok;
                case krnl::pci::status::invalid_arg: return hv_status::invalid_arg;
                case krnl::pci::status::invalid_state: return hv_status::invalid_state;
                case krnl::pci::status::unsupported: return hv_status::unsupported;
                case krnl::pci::status::busy: return hv_status::busy;
                case krnl::pci::status::no_memory: return hv_status::no_memory;
                case krnl::pci::status::hw_fault: return hv_status::hw_fault;
            }
            return hv_status::hw_fault;
        }

        constexpr uint32_t kPtHostVecBase = 0x60u;
        constexpr uint32_t kPtMaxHostVecs = 32u;

        // 宿主机 IDT 向量到所属 VM 运行时的无锁路由表：
        // 中断入口仅做 acquire 读指针 + atomic OR 写入所属 VM 的 pt_pending_irqs。
        struct pt_irq_route {
            umach_kernel_runtime *rt{};
            uint8_t gslot{};
        };

        constinit pt_irq_route g_pt_irq_routes[kPtMaxHostVecs]{};
        constinit uint32_t g_pt_vec_alloc_mask = 0u;
        constinit bool g_pt_irqs_installed = false;

        void krnl_pt_host_lapic_eoi() noexcept {
            krnl::cpu::irq::eoi();
        }

    }  // namespace

}  // namespace syle::mach::detail_rt

extern "C" void syle_krnl_pt_host_irq_dispatch(uint32_t idx) noexcept {
    if (idx < syle::mach::detail_rt::kPtMaxHostVecs) {
        auto *rt = __atomic_load_n(&syle::mach::detail_rt::g_pt_irq_routes[idx].rt, __ATOMIC_ACQUIRE);
        if (rt) {
            __atomic_fetch_or(&rt->pt_pending_irqs, UINT32_C(1) << idx, __ATOMIC_RELEASE);
        }
    }
    syle::mach::detail_rt::krnl_pt_host_lapic_eoi();
}

namespace syle::mach::detail_rt {

    namespace {

#define SYLE_PT_IRQ_STUB(N)                                                       \
    __attribute__((naked)) void krnl_pt_irq_stub_##N() noexcept {                 \
        __asm__ volatile(                                                         \
            "pushq %%rax\n\t"                                                     \
            "pushq %%rcx\n\t"                                                     \
            "pushq %%rdx\n\t"                                                     \
            "pushq %%rsi\n\t"                                                     \
            "pushq %%rdi\n\t"                                                     \
            "pushq %%r8\n\t"                                                      \
            "pushq %%r9\n\t"                                                      \
            "pushq %%r10\n\t"                                                     \
            "pushq %%r11\n\t"                                                     \
            "movl $" #N ", %%edi\n\t"                                             \
            "call syle_krnl_pt_host_irq_dispatch\n\t"                             \
            "popq %%r11\n\t"                                                      \
            "popq %%r10\n\t"                                                      \
            "popq %%r9\n\t"                                                       \
            "popq %%r8\n\t"                                                       \
            "popq %%rdi\n\t"                                                      \
            "popq %%rsi\n\t"                                                      \
            "popq %%rdx\n\t"                                                      \
            "popq %%rcx\n\t"                                                      \
            "popq %%rax\n\t"                                                      \
            "iretq\n\t"                                                           \
            ::: "memory");                                                        \
    }

        SYLE_PT_IRQ_STUB(0)  SYLE_PT_IRQ_STUB(1)  SYLE_PT_IRQ_STUB(2)  SYLE_PT_IRQ_STUB(3)
        SYLE_PT_IRQ_STUB(4)  SYLE_PT_IRQ_STUB(5)  SYLE_PT_IRQ_STUB(6)  SYLE_PT_IRQ_STUB(7)
        SYLE_PT_IRQ_STUB(8)  SYLE_PT_IRQ_STUB(9)  SYLE_PT_IRQ_STUB(10) SYLE_PT_IRQ_STUB(11)
        SYLE_PT_IRQ_STUB(12) SYLE_PT_IRQ_STUB(13) SYLE_PT_IRQ_STUB(14) SYLE_PT_IRQ_STUB(15)
        SYLE_PT_IRQ_STUB(16) SYLE_PT_IRQ_STUB(17) SYLE_PT_IRQ_STUB(18) SYLE_PT_IRQ_STUB(19)
        SYLE_PT_IRQ_STUB(20) SYLE_PT_IRQ_STUB(21) SYLE_PT_IRQ_STUB(22) SYLE_PT_IRQ_STUB(23)
        SYLE_PT_IRQ_STUB(24) SYLE_PT_IRQ_STUB(25) SYLE_PT_IRQ_STUB(26) SYLE_PT_IRQ_STUB(27)
        SYLE_PT_IRQ_STUB(28) SYLE_PT_IRQ_STUB(29) SYLE_PT_IRQ_STUB(30) SYLE_PT_IRQ_STUB(31)
#undef SYLE_PT_IRQ_STUB

        using irq_stub_fn = void (*)();
        constexpr irq_stub_fn kPtIrqStubs[kPtMaxHostVecs] = {
            krnl_pt_irq_stub_0,  krnl_pt_irq_stub_1,  krnl_pt_irq_stub_2,  krnl_pt_irq_stub_3,
            krnl_pt_irq_stub_4,  krnl_pt_irq_stub_5,  krnl_pt_irq_stub_6,  krnl_pt_irq_stub_7,
            krnl_pt_irq_stub_8,  krnl_pt_irq_stub_9,  krnl_pt_irq_stub_10, krnl_pt_irq_stub_11,
            krnl_pt_irq_stub_12, krnl_pt_irq_stub_13, krnl_pt_irq_stub_14, krnl_pt_irq_stub_15,
            krnl_pt_irq_stub_16, krnl_pt_irq_stub_17, krnl_pt_irq_stub_18, krnl_pt_irq_stub_19,
            krnl_pt_irq_stub_20, krnl_pt_irq_stub_21, krnl_pt_irq_stub_22, krnl_pt_irq_stub_23,
            krnl_pt_irq_stub_24, krnl_pt_irq_stub_25, krnl_pt_irq_stub_26, krnl_pt_irq_stub_27,
            krnl_pt_irq_stub_28, krnl_pt_irq_stub_29, krnl_pt_irq_stub_30, krnl_pt_irq_stub_31,
        };

        bool krnl_pt_ensure_host_irqs() noexcept {
            if (g_pt_irqs_installed)
                return true;
            for (uint32_t i = 0u; i < kPtMaxHostVecs; ++i) {
                if (!krnl::cpu::irq::reg(static_cast<uint8_t>(kPtHostVecBase + i), kPtIrqStubs[i]))
                    return false;
            }
            g_pt_irqs_installed = true;
            return true;
        }

        uint32_t krnl_pt_host_bsp_apic_id() noexcept {
            return krnl::cpu::bsp().apic_id();
        }

        bool krnl_pt_alloc_host_vecs(umach_kernel_runtime &rt, uint8_t gslot, uint32_t count,
                                     uint32_t &out_base_idx) noexcept {
            if (count == 0u || count > kPtMaxHostVecs)
                return false;
            const uint32_t mask = (count == 32u) ? UINT32_MAX : ((UINT32_C(1) << count) - 1u);
            for (uint32_t base = 0u; base + count <= kPtMaxHostVecs; ++base) {
                const uint32_t shifted = mask << base;
                if ((g_pt_vec_alloc_mask & shifted) == 0u) {
                    g_pt_vec_alloc_mask |= shifted;
                    for (uint32_t i = 0u; i < count; ++i) {
                        g_pt_irq_routes[base + i].gslot = gslot;
                        __atomic_store_n(&g_pt_irq_routes[base + i].rt, &rt, __ATOMIC_RELEASE);
                    }
                    out_base_idx = base;
                    return true;
                }
            }
            return false;
        }

        void krnl_pt_free_host_vecs(umach_kernel_runtime &rt, uint32_t base_idx, uint32_t count) noexcept {
            if (count == 0u || base_idx >= kPtMaxHostVecs || base_idx + count > kPtMaxHostVecs)
                return;
            for (uint32_t i = 0u; i < count; ++i) {
                __atomic_store_n(&g_pt_irq_routes[base_idx + i].rt, static_cast<umach_kernel_runtime *>(nullptr),
                                 __ATOMIC_RELEASE);
                g_pt_irq_routes[base_idx + i].gslot = 0u;
            }
            const uint32_t mask = ((count == 32u) ? UINT32_MAX : ((UINT32_C(1) << count) - 1u)) << base_idx;
            __atomic_fetch_and(&rt.pt_pending_irqs, ~mask, __ATOMIC_RELEASE);
            g_pt_vec_alloc_mask &= ~mask;
        }

        uint32_t krnl_pt_free_vec_capacity() noexcept {
            uint32_t best = 0u, cur = 0u;
            for (uint32_t i = 0u; i < kPtMaxHostVecs; ++i) {
                if ((g_pt_vec_alloc_mask & (UINT32_C(1) << i)) == 0u) {
                    if (++cur > best)
                        best = cur;
                } else {
                    cur = 0u;
                }
            }
            return best;
        }

        uint32_t krnl_pci_cfg_read32(void *, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) noexcept {
            return krnl::dev::pci::cfg_rd32({0u, bus, dev, fn}, off);
        }

        void krnl_pci_cfg_write32(void *, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t val) noexcept {
            krnl::dev::pci::cfg_wr32({0u, bus, dev, fn}, off, val);
        }

        void krnl_pci_cfg_write16(void *, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint16_t val) noexcept {
            krnl::dev::pci::cfg_wr16({0u, bus, dev, fn}, off, val);
        }

        constexpr krnl::pci::pci_cfg_ops kHostPciConfig{
            nullptr, krnl_pci_cfg_read32, krnl_pci_cfg_write32, krnl_pci_cfg_write16};

        umach_kernel_runtime *resolve_dev_runtime(void *ctx, uint64_t vm_id) noexcept {
            if (!ctx || vm_id == 0u)
                return nullptr;
            const auto &table = *static_cast<const mem_pool_table *>(ctx);
            for (size_t i = 0u; i < table.count; ++i) {
                auto *rt = table.slots ? table.slots[i] : nullptr;
                if (rt && rt->vm_id() == vm_id)
                    return rt;
            }
            return nullptr;
        }

        bool isolation_pending(const umach_kernel_runtime &rt) noexcept {
            if (rt.pt_root_retry)
                return true;
            for (const auto &slot : rt.pci_slots)
                if (slot.rollback_pending || (slot.hardware && slot.hardware->dma().quarantined()))
                    return true;
            return false;
        }

        bool accessible(const pci_slot &slot) noexcept {
            return slot.assigned && slot.owner && slot.hardware && slot.hardware->dma().bound() &&
                   !isolation_pending(*slot.owner);
        }

        void krnl_pt_sync_slot_irqs(pci_slot &slot) noexcept {
            if (!accessible(slot) || slot.irq_count == 0u)
                return;
            const uint32_t host_bsp = krnl_pt_host_bsp_apic_id();
            const uint32_t host_vec = kPtHostVecBase + slot.host_vec_base_idx;
            const uint64_t unmasked = slot.pt.compute_msix_unmasked_mask(slot.irq_count);
            const bool msi_active = slot.pt.is_msi_active();
            slot.hw_quiesced = false;
            if (!slot.hardware->sync_interrupts(host_bsp, host_vec, slot.irq_count, unmasked,
                                                slot.pt.guest_msix_ctrl, msi_active))
                slot.rollback_pending = true;
        }

        uint32_t krnl_slot_cfg_read32(void *ctx, uint8_t off) noexcept {
            auto *slot = static_cast<pci_slot *>(ctx);
            return slot->hardware->read32(off);
        }

        void krnl_slot_cfg_write32(void *ctx, uint8_t off, uint32_t val) noexcept {
            auto *slot = static_cast<pci_slot *>(ctx);
            if (accessible(*slot)) {
                slot->hw_quiesced = false;
                slot->hardware->write32(off, val);
            }
        }

        void krnl_slot_cfg_write16(void *ctx, uint8_t off, uint16_t val) noexcept {
            auto *slot = static_cast<pci_slot *>(ctx);
            if (accessible(*slot)) {
                slot->hw_quiesced = false;
                slot->hardware->write16(off, val);
            }
        }

        void krnl_slot_on_cmd_write(void *ctx, uint16_t cmd) noexcept {
            auto *slot = static_cast<pci_slot *>(ctx);
            if ((cmd & 0x0007u) != 0u)
                slot->hw_quiesced = false;
        }

        void krnl_slot_sync_irqs_cb(void *ctx) noexcept {
            auto *slot = static_cast<pci_slot *>(ctx);
            krnl_pt_sync_slot_irqs(*slot);
        }

        bool krnl_slot_bar_mmio_rw(void *ctx, unsigned bar_idx, uint64_t off, uint8_t width, bool write,
                                   uint64_t &val) noexcept {
            auto *slot = static_cast<pci_slot *>(ctx);
            if (!slot || !accessible(*slot) || bar_idx >= 6u || !slot->bar_host_va[bar_idx] ||
                (width != 1 && width != 2 && width != 4 && width != 8) || (off & (width - 1u)) ||
                off > slot->pt.bars[bar_idx].size || width > slot->pt.bars[bar_idx].size - off)
                return false;
            volatile uint8_t *p = slot->bar_host_va[bar_idx] + off;
            if (write) {
                if (width == 1u)
                    *p = static_cast<uint8_t>(val & 0xffu);
                else if (width == 2u)
                    *reinterpret_cast<volatile uint16_t *>(p) = static_cast<uint16_t>(val & 0xffffu);
                else if (width == 4u)
                    *reinterpret_cast<volatile uint32_t *>(p) = static_cast<uint32_t>(val & 0xffffffffu);
                else
                    *reinterpret_cast<volatile uint64_t *>(p) = val;
            } else {
                if (width == 1u)
                    val = *p;
                else if (width == 2u)
                    val = *reinterpret_cast<volatile uint16_t *>(p);
                else if (width == 4u)
                    val = *reinterpret_cast<volatile uint32_t *>(p);
                else
                    val = *reinterpret_cast<volatile uint64_t *>(p);
            }
            krnl::pci::observe_mmio(slot->observations, bar_idx, off, width, write, val);
            return true;
        }

        pt_host_cfg_ops krnl_make_slot_cfg_ops(pci_slot &slot) noexcept {
            return {&slot, krnl_slot_cfg_read32, krnl_slot_cfg_write32, krnl_slot_cfg_write16,
                    krnl_slot_on_cmd_write, krnl_slot_sync_irqs_cb, krnl_slot_bar_mmio_rw};
        }

        io_status krnl_pt_bar_mmio_tx(void *ctx, uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept {
            auto *slot = static_cast<pci_slot *>(ctx);
            if (!slot || !accessible(*slot))
                return io_status::fault;
            const auto ops = krnl_make_slot_cfg_ops(*slot);
            return slot->pt.handle_bar_mmio(gpa, width, write, val, ops);
        }

        constexpr dev_ops kKernelPtBarMmioOps{.mmio_tx = krnl_pt_bar_mmio_tx};

        bool krnl_withdraw_slot_guest_bars(pci_slot &slot) noexcept {
            return !slot.guest_bars || slot.guest_bars->withdraw(slot.pt);
        }

        bool krnl_finish_slot_guest_bars(pci_slot &slot, bool rewind_uncommitted) noexcept {
            if (!slot.guest_bars)
                return true;
            if (!slot.guest_bars->finish(slot.pt, rewind_uncommitted))
                return false;
            slot.guest_bars = nullptr;
            return true;
        }

        bool krnl_pt_quiesce_slot_and_free_irqs(umach_kernel_runtime &rt, pci_slot &slot) noexcept {
            if (!krnl_withdraw_slot_guest_bars(slot))
                return false;
            if (!slot.hw_quiesced) {
                if (!slot.hardware->quiesce())
                    return false;
                slot.hw_quiesced = true;
            }
            if (slot.irq_count > 0u) {
                krnl_pt_free_host_vecs(rt, slot.host_vec_base_idx, slot.irq_count);
                slot.irq_count = 0u;
                slot.host_vec_base_idx = 0u;
            }
            return true;
        }

        size_t krnl_collect_dma_ram_ranges(const umach_kernel_runtime &rt, krnl::mem::dma::range (&out)[2]) noexcept {
            if (!rt.manager || !rt.manager->memory())
                return 0u;
            constexpr uint64_t k2M = UINT64_C(0x200000);
            const uint64_t probes[2] = {0u, UINT64_C(0x100000000)};
            size_t count = 0u;
            for (uint64_t base : probes) {
                const auto *r = rt.manager->memory()->find(base);
                if (!r || r->kind != region_kind::ram || r->gpa != base || r->size == 0u ||
                    (r->gpa & (k2M - 1u)) != 0u || (r->size & (k2M - 1u)) != 0u)
                    continue;
                if (r->backing.kind != backing_kind::pages)
                    continue;
                const size_t page_count = static_cast<size_t>(r->size / 4096u);
                uint64_t first_hpa = 0u;
                if (page_count == 0u || (page_count & 511u) != 0u ||
                    !r->backing.resolve_page(0u, first_hpa) || first_hpa == 0u)
                    continue;
                auto resolve_dma_page = [](const void *ctx, size_t idx, uint64_t &out_hpa) noexcept -> bool {
                    const auto *region = static_cast<const mem_region *>(ctx);
                    return region && region->backing.resolve_page(static_cast<uint64_t>(idx) * 4096u, out_hpa);
                };
                out[count++] = {r->gpa, nullptr, page_count, resolve_dma_page, r};
            }
            return count;
        }

        pci_slot *find_owner(umach_kernel_runtime &rt, uint16_t bdf) noexcept {
            for (auto &slot : rt.pci_slots)
                if (slot.hardware && slot.hardware->held() && slot.bdf == bdf)
                    return &slot;
            return nullptr;
        }

        // VT-d installs all authorized RAM ranges together. Derive membership
        // from successful per-function mappings, excluding flush-only records.
        // Rebuild only after all users of the previous root have stopped DMA.
        bool rebuild_root(umach_kernel_runtime &rt, pci_slot &changed, bool add,
                          const krnl::mem::dma::range (&ranges)[2], size_t n) noexcept {
            if (!changed.hw_quiesced || rt.running || (add && rt.pt_root_retry))
                return false;
            krnl::mem::dma::bdf devices[::vmm::admit::kMaxGuestSlots]{};
            unsigned count = 0;
            for (const auto &slot : rt.pci_slots) {
                if (&slot == &changed ? !add : !slot.hardware || !slot.hardware->dma().mapped_count())
                    continue;
                if (!slot.hw_quiesced)
                    return false;
                const auto bdf = slot.hardware->bdf();
                devices[count++] = {bdf.bus, bdf.dev, bdf.fn};
            }
            if (count && (!n || n > 2))
                return false;
            rt.pt_root_retry = true;
            if (krnl::mem::dma::active() && !krnl::mem::dma::disable())
                return false;
            if (count && !krnl::mem::dma::enable(devices, count, ranges, n))
                return false;
            rt.pt_root_retry = false;
            return true;
        }

        bool remove_from_root(umach_kernel_runtime &rt, pci_slot &slot) noexcept {
            krnl::mem::dma::range ranges[2]{};
            const auto count = krnl_collect_dma_ram_ranges(rt, ranges);
            return rebuild_root(rt, slot, false, ranges, count);
        }

        bool krnl_iommu_map_dma(void *ctx, uint16_t bdf, uint64_t gpa, uint64_t hpa, uint64_t size,
                                unsigned perms) noexcept {
            if (!ctx)
                return false;
            auto &rt = *static_cast<umach_kernel_runtime *>(ctx);
            auto *slot = find_owner(rt, bdf);
            if (!slot || !slot->hw_quiesced || slot->rollback_pending || rt.pt_root_retry || perms != 3u ||
                !krnl::mem::dma::supported({static_cast<uint8_t>(bdf >> 8),
                    static_cast<uint8_t>((bdf >> 3) & 31u), static_cast<uint8_t>(bdf & 7u)}))
                return false;
            krnl::mem::dma::range ranges[2]{};
            const size_t range_count = krnl_collect_dma_ram_ranges(rt, ranges);
            if (range_count == 0u)
                return false;
            bool matched = false;
            for (size_t i = 0u; i < range_count; ++i) {
                uint64_t first_hpa = 0u;
                if (ranges[i].iova == gpa &&
                    static_cast<uint64_t>(ranges[i].cnt) * 4096u == size &&
                    ranges[i].resolve(0u, first_hpa) && first_hpa == hpa) {
                    matched = true;
                    break;
                }
            }
            if (!matched)
                return false;
            return slot->hardware->dma().mapped_count() ? krnl::mem::dma::active() :
                   rebuild_root(rt, *slot, true, ranges, range_count);
        }

        bool krnl_iommu_unmap_dma(void *ctx, uint16_t bdf, uint64_t gpa, uint64_t size) noexcept {
            if (!ctx)
                return false;
            auto &rt = *static_cast<umach_kernel_runtime *>(ctx);
            auto *slot = find_owner(rt, bdf);
            if (!slot || !slot->hw_quiesced || !size || ((size | gpa) & 4095u))
                return false;
            const size_t mapped = slot->hardware->dma().mapped_count();
            if (mapped > 1u)
                return true; // The last range removes this BDF from the shared root.
            return mapped == 1u && remove_from_root(rt, *slot);
        }

        bool krnl_iommu_flush_iotlb(void *, uint16_t bdf) noexcept {
            return krnl::mem::dma::flush(bdf);
        }

        // Both partial acquisition and final revocation follow the same order.
        // Keep the owner reachable until the last dependent resource is gone.
        bool release_slot(umach_kernel_runtime &rt, pci_slot &slot) noexcept {
            slot.rollback_pending = true;
            if (!krnl_pt_quiesce_slot_and_free_irqs(rt, slot) || !slot.hardware->dma().drain())
                return false;
            if (rt.pt_root_retry && !remove_from_root(rt, slot))
                return false;
            if (!krnl_finish_slot_guest_bars(slot, !slot.assigned))
                return false;
            if (!slot.hardware->restore()) {
                slot.hw_quiesced = false;
                return false;
            }
            slot.hardware->~function();
            slot.hardware = nullptr;
            slot.owner = nullptr;
            for (auto &va : slot.bar_host_va)
                va = nullptr;
            slot.pt.reset_guest_state();
            slot.pt.guest_pci_slot = 0u;
            slot.assigned = slot.rollback_pending = slot.hw_quiesced = false;
            slot.bdf = 0;
            return true;
        }

        bool krnl_dev_assign(void *ctx, uint64_t vm_id, uint16_t bdf, uint8_t gslot, uint16_t &irqs_out) noexcept {
            auto *rt = resolve_dev_runtime(ctx, vm_id);
            if (!rt || gslot >= ::vmm::admit::kMaxGuestSlots || !rt->manager || !rt->manager->memory())
                return false;
            auto &slot = rt->pci_slots[gslot];
            if (slot.hardware || slot.guest_bars || isolation_pending(*rt) || find_owner(*rt, bdf))
                return false;
            const unsigned guest_pci_slot = ::vmm::admit::guest_slot(gslot);
            if (guest_pci_slot == 0u || guest_pci_slot >= 32u)
                return false;
            const uint8_t bus = static_cast<uint8_t>(bdf >> 8);
            const uint8_t dev = static_cast<uint8_t>((bdf >> 3) & 31u);
            const uint8_t fn = static_cast<uint8_t>(bdf & 7u);
            if (!krnl::mem::dma::supported({bus, dev, fn}))
                return false;
            auto *hw = ::new (slot.storage) krnl::pci::function();
            if (from_pci_status(hw->acquire({0u, bus, dev, fn}, kHostPciConfig)) != hv_status::ok) {
                hw->~function();
                return false;
            }
            slot.owner = rt;
            slot.hardware = hw;
            slot.bdf = bdf;
            slot.observations = {};
            slot.observations.is_nvme = (hw->read32(8u) >> 8) == 0x010802u;
            const auto msi_cap = hw->msi_cap();
            const auto msix_cap = hw->msix_cap();
            auto abort_early = [&]() noexcept -> bool {
                (void)release_slot(*rt, slot); // Refusal leaves rollback_pending set for REAP.
                return false;
            };
            if (!hw->quiesce())
                return abort_early();
            slot.hw_quiesced = true;
            krnl::pci::probed_bar probed[6]{};
            if (!hw->probe_bars(probed))
                return abort_early();

            /* The platform maps host BARs. This VM owns guest placement and registration. */
            auto &guest_bars = rt->manager->guest_bar_routes();
            if (!guest_bars.begin(slot.pt, &slot, kKernelPtBarMmioOps))
                return abort_early();
            slot.guest_bars = &guest_bars;
            for (unsigned i = 0u; i < 6u; ++i)
                slot.bar_host_va[i] = nullptr;
            uint64_t bar_sizes[6]{};
            bool bar_has_va[6]{};
            for (unsigned i = 0u; i < 6u; ++i) {
                if (probed[i].size == 0u || probed[i].io)
                    continue;
                if (!guest_bars.can_place(slot.pt, i, probed[i].size, probed[i].wide))
                    return abort_early();
                auto *va = reinterpret_cast<volatile uint8_t *>(
                    krnl::mem::pgt::mmio(probed[i].host, probed[i].size, krnl::mem::pgt::cache::uc).get());
                if (!va)
                    return abort_early();
                slot.bar_host_va[i] = va;
                if (!guest_bars.expose(slot.pt, i, probed[i].host, probed[i].size, probed[i].flags, probed[i].wide))
                    return abort_early();
                if (!slot.pt.bar_placement_valid(i, slot.pt.bars[i].guest_base, probed[i].host, probed[i].size,
                                                 probed[i].wide))
                    return abort_early();
                bar_sizes[i] = probed[i].size;
                bar_has_va[i] = true;
                if (probed[i].wide && i + 1u < 6u)
                    ++i;
            }

            /* Validate and prepare MSI-X table or MSI fallback, and allocate host IDT vectors. */
            krnl::pci::msix_layout layout{};
            volatile uint32_t *table = nullptr;
            slot.pt.reset_guest_state();
            bool msix_usable = false;
            uint32_t req_irqs = 1u;
            if (msix_cap != 0u) {
                const uint16_t msix_ctrl = hw->msix_control();
                const uint32_t table_reg = hw->read32(msix_cap + 4u);
                const uint32_t pba_reg = hw->read32(msix_cap + 8u);
                const uint32_t free_vecs = krnl_pt_free_vec_capacity();
                if (krnl::pci::validate_msix(msix_ctrl, table_reg, pba_reg, bar_sizes, bar_has_va,
                                         kPtMaxMsixEntries, free_vecs, layout)) {
                    const uint8_t tbar = static_cast<uint8_t>(table_reg & 7u);
                    const uint64_t toff = static_cast<uint64_t>(table_reg & ~7u);
                    const uint8_t pbar = static_cast<uint8_t>(pba_reg & 7u);
                    const uint64_t poff = static_cast<uint64_t>(pba_reg & ~7u);
                    msix_usable = true;
                    slot.pt.msix_phys_count = layout.phys_count;
                    slot.pt.msix_table_bar = tbar;
                    slot.pt.msix_table_off = toff;
                    slot.pt.msix_pba_bar = pbar;
                    slot.pt.msix_pba_off = poff;
                    slot.pt.has_msix_pba = true;
                    table = reinterpret_cast<volatile uint32_t *>(slot.bar_host_va[tbar] + toff);
                    req_irqs = layout.irq_count;
                } else if (msi_cap == 0u) {
                    return abort_early();
                }
            }
            const bool msi_64bit = hw->msi_64bit();
            const auto slot_cfg_ops = krnl_make_slot_cfg_ops(slot);
            slot.pt.configure_caps(msi_cap, msix_cap, msi_64bit, msix_usable, slot_cfg_ops, hw->pm_cap());

            uint32_t vec_base_idx = 0u;
            if (!krnl_pt_alloc_host_vecs(*rt, gslot, req_irqs, vec_base_idx))
                return abort_early();
            slot.host_vec_base_idx = vec_base_idx;
            slot.irq_count = req_irqs;
            if (!krnl_pt_ensure_host_irqs())
                return abort_early();

            krnl::mem::dma::range ranges[2]{};
            const size_t range_count = krnl_collect_dma_ram_ranges(*rt, ranges);
            if (!range_count || (msix_usable && !hw->prepare_msix(table, layout)))
                return abort_early();
            const krnl::pci::iommu_ops iops{rt, krnl_iommu_map_dma, krnl_iommu_unmap_dma, krnl_iommu_flush_iotlb};
            for (size_t i = 0u; i < range_count; ++i) {
                const uint64_t span_size = static_cast<uint64_t>(ranges[i].cnt) * 4096u;
                uint64_t first_hpa = 0u;
                if (!ranges[i].resolve(0u, first_hpa) ||
                    from_pci_status(hw->dma().bind(iops, ranges[i].iova, first_hpa, span_size, 3u)) != hv_status::ok)
                    return abort_early();
            }
            slot.pt.guest_pci_slot = static_cast<uint8_t>(guest_pci_slot);
            slot.assigned = true;
            slot.rollback_pending = false;
            irqs_out = static_cast<uint16_t>(req_irqs);
            return true;
        }

        free_rc krnl_dev_try_revoke(void *ctx, uint64_t vm_id, uint16_t bdf, uint8_t gslot) noexcept {
            if (gslot >= ::vmm::admit::kMaxGuestSlots)
                return free_rc::ok;
            auto *rt = resolve_dev_runtime(ctx, vm_id);
            if (!rt)
                return free_rc::retry;
            auto &slot = rt->pci_slots[gslot];
            if ((!slot.assigned && !slot.rollback_pending) || slot.bdf != bdf)
                return free_rc::ok;
            return release_slot(*rt, slot) ? free_rc::ok : free_rc::retry;
        }

    }  // namespace

    bool krnl_host_has_iommu() noexcept {
        constexpr unsigned bdf = SYLE_PLATFORM_IOMMU_BDF;
        return bdf <= 0xffffu && krnl::mem::dma::supported({static_cast<uint8_t>(bdf >> 8),
                                                            static_cast<uint8_t>((bdf >> 3) & 31u),
                                                            static_cast<uint8_t>(bdf & 7u)});
    }

    dev_backend_ops krnl_dev_backend_ops() noexcept {
        return {krnl_dev_assign, krnl_dev_try_revoke};
    }

    void krnl_scan_and_register_pci(umach_kernel_runtime &rt) noexcept {
        if (!rt.manager)
            return;
        auto &ctrl = rt.manager->controller();
        if (ctrl.registered_pci_count() != 0u)
            return;
        struct host_block_controller boot_ctrl{};
        const bool has_boot_ctrl = host_block_boot_controller(&boot_ctrl);
        krnl::dev::pci::bdf boot_bdf{};
        if (has_boot_ctrl)
            boot_bdf = {0u, boot_ctrl.bus, boot_ctrl.device, boot_ctrl.function};

        krnl::dev::pci::desc scanned[::vmm::admit::kMaxDevs]{};
        const uint32_t scanned_cnt = krnl::dev::pci::scan(scanned, static_cast<uint32_t>(::vmm::admit::kMaxDevs));
        rt.pt_candidate_count = 0u;
        if (scanned_cnt == 0u)
            return;

        if (!has_boot_ctrl) {
            for (uint32_t i = 0u; i < scanned_cnt; ++i) {
                if ((scanned[i].cls >> 16u) == 0x01u)
                    scanned[i].host_resv = true;
            }
        }

        if (!ctrl.register_pci_from_krnl(scanned, scanned_cnt, has_boot_ctrl, boot_bdf,
                                         krnl::dev::pci::host_resv, ::vmm::admit::kMaxGuestSlots, kPtMaxHostVecs))
            return;

        const uint64_t vm_id = rt.manager->vm_id();
        for (uint32_t i = 0u; i < scanned_cnt && rt.pt_candidate_count < ::vmm::admit::kMaxGuestSlots; ++i) {
            const uint16_t bdf = scanned[i].loc.packed();
            if (ctrl.can_assign_dev(vm_id, bdf))
                rt.pt_candidate_bdfs[rt.pt_candidate_count++] = bdf;
        }
    }

    bool krnl_pt_has_pending_rollback(const umach_kernel_runtime &rt) noexcept {
        for (const auto &slot : rt.pci_slots)
            if (slot.hardware || slot.rollback_pending)
                return true;
        return rt.pt_root_retry;
    }

    bool krnl_assign_guest_pci_devices(umach_kernel_runtime &rt) noexcept {
        if (!rt.manager || rt.pt_candidate_count == 0u)
            return true;
        if (krnl_pt_has_pending_rollback(rt))
            return false;
        if (!rt.manager->guest_bar_routes().reset_if_empty())
            return false;
        for (uint32_t i = 0u; i < rt.pt_candidate_count && rt.pt_grant_count < ::vmm::admit::kMaxGuestSlots; ++i) {
            pt_grant grant{};
            if (rt.manager->assign_dev(rt.pt_candidate_bdfs[i], grant)) {
                rt.pt_grants[rt.pt_grant_count++] = grant;
            } else if (rt.pt_grant_count > 0u || krnl::mem::dma::active() || krnl_pt_has_pending_rollback(rt)) {
                return false;
            }
        }
        if (rt.pt_grant_count > 0u && !rt.pci_cfg_registered) {
            if (!rt.manager->bus_devs().register_pio(0xcf8u, 4u, &rt, &krnl_pci_cfg_ops()))
                return false;
            if (!rt.manager->bus_devs().register_pio(0xcfcu, 4u, &rt, &krnl_pci_cfg_data_ops())) {
                (void)rt.manager->bus_devs().unregister_pio(0xcf8u, 4u, &rt);
                return false;
            }
            rt.pci_cfg_registered = true;
        }
        return true;
    }

    void krnl_snapshot_stopped_pci_devices(umach_kernel_runtime &rt) noexcept {
        if (rt.pt_grant_count == 0u)
            return;
        rt.pt_stopped_count = rt.pt_grant_count;
        for (uint32_t i = 0u; i < rt.pt_grant_count && i < ::vmm::admit::kMaxGuestSlots; ++i) {
            const uint16_t bdf = rt.pt_grants[i].bdf;
            const uint8_t gslot = rt.pt_grants[i].gslot;
            rt.pt_stopped_bdfs[i] = bdf;
            rt.pt_stopped_states[i] = {};
            if (gslot < ::vmm::admit::kMaxGuestSlots && rt.pci_slots[gslot].assigned &&
                rt.pci_slots[gslot].bdf == bdf) {
                rt.pt_stopped_states[i] = rt.pci_slots[gslot].pt.snapshot_guest_state(bdf);
            }
        }
    }

    bool krnl_restore_stopped_pci_devices(umach_kernel_runtime &rt) noexcept {
        if (!rt.pt_revoked_on_stop)
            return true;
        if (!rt.manager || rt.pt_stopped_count == 0u) {
            rt.pt_revoked_on_stop = false;
            rt.pt_stopped_count = 0u;
            return true;
        }
        if (krnl_pt_has_pending_rollback(rt) || rt.manager->has_retained_devs())
            return false;
        if (!rt.manager->guest_bar_routes().reset_if_empty())
            return false;
        for (uint32_t i = 0u; i < rt.pt_stopped_count; ++i) {
            pt_grant grant{};
            if (!rt.manager->assign_dev(rt.pt_stopped_bdfs[i], grant)) {
                (void)krnl_revoke_guest_pci_devices(rt);
                return false;
            }
            rt.pt_grants[rt.pt_grant_count++] = grant;
        }
        if (rt.pt_grant_count > 0u && !rt.pci_cfg_registered) {
            if (!rt.manager->bus_devs().register_pio(0xcf8u, 4u, &rt, &krnl_pci_cfg_ops()) ||
                !rt.manager->bus_devs().register_pio(0xcfcu, 4u, &rt, &krnl_pci_cfg_data_ops())) {
                (void)rt.manager->bus_devs().unregister_pio(0xcf8u, 4u, &rt);
                (void)krnl_revoke_guest_pci_devices(rt);
                return false;
            }
            rt.pci_cfg_registered = true;
        }
        /* Replay Guest Command & MSI/MSI-X programming AFTER all shared VT-d devices are attached. */
        for (uint32_t i = 0u; i < rt.pt_grant_count && i < rt.pt_stopped_count; ++i) {
            const uint8_t gslot = rt.pt_grants[i].gslot;
            const auto &st = rt.pt_stopped_states[i];
            if (gslot < ::vmm::admit::kMaxGuestSlots && rt.pci_slots[gslot].assigned &&
                st.valid && st.bdf == rt.pci_slots[gslot].bdf) {
                const auto ops = krnl_make_slot_cfg_ops(rt.pci_slots[gslot]);
                rt.pci_slots[gslot].pt.apply_guest_state(st, ops);
            }
        }
        for (uint32_t i = 0u; i < rt.pt_stopped_count; ++i)
            rt.pt_stopped_states[i] = {};
        rt.pt_revoked_on_stop = false;
        rt.pt_stopped_count = 0u;
        return true;
    }

    bool krnl_revoke_guest_pci_devices(umach_kernel_runtime &rt) noexcept {
        if (!rt.manager)
            return true;
        const uint64_t target_vm_id = rt.manager->vm_id();
        auto &ctrl = rt.manager->controller();
        /* Phase 1: quiesce ALL assigned/pending devices BEFORE unbinding shared VT-d domain
         * or freeing host IRQ vectors. */
        bool ok = true;
        for (uint8_t s = 0u; s < ::vmm::admit::kMaxGuestSlots; ++s) {
            auto &slot = rt.pci_slots[s];
            if (!slot.assigned && !slot.rollback_pending)
                continue;
            slot.rollback_pending = true;
            if (!krnl_pt_quiesce_slot_and_free_irqs(rt, slot))
                ok = false;
        }
        if (!ok)
            return false;
        /* Phase 2: revoke grants, reap retained devices, and retry any partial rollbacks. */
        while (rt.pt_grant_count > 0u) {
            auto grant = rt.pt_grants[--rt.pt_grant_count];
            rt.pt_grants[rt.pt_grant_count] = {};
            if (!ctrl.try_revoke_dev(target_vm_id, grant))
                ok = false;
        }
        if (!ctrl.reap_devs(target_vm_id))
            ok = false;
        for (uint8_t s = 0u; s < ::vmm::admit::kMaxGuestSlots; ++s) {
            auto &slot = rt.pci_slots[s];
            if (slot.assigned || !slot.rollback_pending)
                continue;
            if (!release_slot(rt, slot))
                ok = false;
        }
        const bool any_other_vm_dma =
            ctrl.assigned_dev_count(0u) > 0u || ctrl.has_retained_devs(0u);
        if (ok && !ctrl.has_retained_devs(target_vm_id) && !krnl_pt_has_pending_rollback(rt)) {
            if (!any_other_vm_dma && krnl::mem::dma::active() && !krnl::mem::dma::disable())
                ok = false;
        }
        if (ok && !rt.manager->guest_bar_routes().reset_if_empty())
            ok = false;
        return ok && !ctrl.has_retained_devs(target_vm_id) && !krnl_pt_has_pending_rollback(rt) &&
               (any_other_vm_dma || !krnl::mem::dma::active());
    }

    void krnl_pt_deliver_pending_irqs(umach_kernel_runtime &rt) noexcept {
        if (!rt.manager || rt.vcpu_count == 0u)
            return;
        uint32_t pend = __atomic_exchange_n(&rt.pt_pending_irqs, 0u, __ATOMIC_ACQ_REL);
        if (pend == 0u)
            return;
        for (uint32_t idx = 0u; idx < kPtMaxHostVecs && pend != 0u; ++idx) {
            if ((pend & (UINT32_C(1) << idx)) == 0u)
                continue;
            pend &= ~(UINT32_C(1) << idx);
            for (uint8_t s = 0u; s < ::vmm::admit::kMaxGuestSlots; ++s) {
                const auto &slot = rt.pci_slots[s];
                if (!accessible(slot) || slot.irq_count == 0u ||
                    idx < slot.host_vec_base_idx || idx >= slot.host_vec_base_idx + slot.irq_count)
                    continue;
                const uint32_t local_irq = idx - slot.host_vec_base_idx;
                uint64_t g_addr = 0u;
                uint32_t g_data = 0u;
                if (slot.pt.resolve_guest_irq(local_irq, g_addr, g_data)) {
                    const uint8_t gvec = static_cast<uint8_t>(g_data & 0xffu);
                    const uint32_t dst_apic = static_cast<uint32_t>((g_addr >> 12) & 0xffu);
                    const uint32_t dst_vcpu = (dst_apic < rt.vcpu_count) ? dst_apic : 0u;
                    if (gvec >= 0x10u) {
                        (void)rt.manager->inject_msi(dst_vcpu, gvec);
                        const uint32_t online = krnl_pcpu_count(nullptr);
                        if (online > 1u) {
                            const uint32_t target_pcpu = dst_vcpu % online;
                            if (target_pcpu != krnl_current_pcpu(nullptr))
                                (void)krnl_kick_pcpu(nullptr, target_pcpu);
                        }
                    }
                }
                break;
            }
        }
    }

    io_status krnl_pt_guest_pci_cfg(umach_kernel_runtime &rt, uint8_t dev_fn, unsigned reg_off, uint8_t width,
                                    bool write, uint64_t &val) noexcept {
        if (reg_off >= 256u || (width != 1u && width != 2u && width != 4u))
            return io_status::rejected;
        if ((dev_fn & 7u) != 0u) {
            if (!write)
                val = (width == 1u) ? 0xffu : (width == 2u) ? 0xffffu : UINT32_C(0xffffffff);
            return io_status::ok;
        }
        const uint8_t pci_dev = static_cast<uint8_t>(dev_fn >> 3);
        pci_slot *slot = nullptr;
        for (uint8_t s = 0u; s < ::vmm::admit::kMaxGuestSlots; ++s) {
            if (rt.pci_slots[s].assigned && rt.pci_slots[s].pt.guest_pci_slot == pci_dev) {
                slot = &rt.pci_slots[s];
                break;
            }
        }
        if (!slot) {
            if (!write)
                val = (width == 1u) ? 0xffu : (width == 2u) ? 0xffffu : UINT32_C(0xffffffff);
            return io_status::ok;
        }
        if (!accessible(*slot))
            return io_status::fault;
        const auto ops = krnl_make_slot_cfg_ops(*slot);
        return slot->pt.handle_cfg_rw(reg_off, width, write, val, ops) ? io_status::ok : io_status::rejected;
    }

}  // namespace syle::mach::detail_rt
#endif
