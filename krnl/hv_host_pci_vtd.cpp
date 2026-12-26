#include "hv_host_runtime.hpp"
#include "devices/platform_policy.h"
#include "devices/pci/function.hpp"
#include "devices/pci/diagnostics.hpp"

#include <new>

#ifdef SYLE_KERNEL
#include "../include/syle/host_interrupt.h"

namespace syle::mach::detail_rt {

    namespace {

        constexpr uint32_t kPtHostVecBase = 0x60u;
        constexpr uint32_t kPtMaxHostVecs = 32u;

        constinit uint32_t g_pt_pending_irqs = 0u;
        constinit uint32_t g_pt_vec_alloc_mask = 0u;
        constinit bool g_pt_irqs_installed = false;
        constinit bool g_pt_host_x2apic = false;
        constinit volatile uint32_t *g_pt_lapic_eoi_va = nullptr;

        inline uint64_t pt_read_msr(uint32_t msr) noexcept {
            uint32_t lo = 0u, hi = 0u;
            __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
            return (static_cast<uint64_t>(hi) << 32) | lo;
        }

        inline void pt_write_msr(uint32_t msr, uint64_t val) noexcept {
            __asm__ volatile("wrmsr" ::"c"(msr), "a"(static_cast<uint32_t>(val)),
                             "d"(static_cast<uint32_t>(val >> 32)));
        }

        void krnl_pt_host_lapic_eoi() noexcept {
#ifdef SYLE_HOST_SMP
            if (g_host.host_bsp_apic) {
                krnl::cpu::ref().apic_eoi(g_host.host_bsp_apic);
                return;
            }
#endif
            if (g_pt_host_x2apic) {
                pt_write_msr(0x80bu, 0u);
            } else if (g_pt_lapic_eoi_va) {
                *g_pt_lapic_eoi_va = 0u;
            }
        }

    }  // namespace

}  // namespace syle::mach::detail_rt

extern "C" void syle_krnl_pt_host_irq_dispatch(uint32_t idx) noexcept {
    if (idx < syle::mach::detail_rt::kPtMaxHostVecs) {
        __atomic_fetch_or(&syle::mach::detail_rt::g_pt_pending_irqs, UINT32_C(1) << idx, __ATOMIC_RELEASE);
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
            const uint64_t apic_base = pt_read_msr(0x1bu);
            const bool apic_enabled = (apic_base & (UINT64_C(1) << 11)) != 0u;
            const bool x2apic = apic_enabled && ((apic_base & (UINT64_C(1) << 10)) != 0u);
            volatile uint32_t *eoi_va = nullptr;
#ifdef SYLE_HOST_SMP
            const bool use_bsp_apic = g_host.host_topology_ready;
#else
            const bool use_bsp_apic = false;
#endif
            if (!use_bsp_apic && !x2apic) {
                if (!apic_enabled)
                    return false;
                auto *va = reinterpret_cast<volatile uint8_t *>(
                    krnl::page::ref().mmio(apic_base & UINT64_C(0x000ffffffffff000), 4096u).get());
                if (!va)
                    return false;
                eoi_va = reinterpret_cast<volatile uint32_t *>(va + 0xb0u);
            }
            g_pt_host_x2apic = x2apic;
            g_pt_lapic_eoi_va = eoi_va;
            for (uint32_t i = 0u; i < kPtMaxHostVecs; ++i)
                exceptions_set_irq(kPtHostVecBase + i, kPtIrqStubs[i]);
            g_pt_irqs_installed = true;
            return true;
        }

        uint32_t krnl_pt_host_bsp_apic_id() noexcept {
            if (g_host.host_topology_ready)
                return g_host.host_apic_ids[0];
            uint32_t eax = 0u, ebx = 0u, ecx = 0u, edx = 0u;
            __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
            return (ebx >> 24) & 0xffu;
        }

        bool krnl_pt_alloc_host_vecs(uint32_t count, uint32_t &out_base_idx) noexcept {
            if (count == 0u || count > kPtMaxHostVecs)
                return false;
            const uint32_t mask = (count == 32u) ? UINT32_MAX : ((UINT32_C(1) << count) - 1u);
            for (uint32_t base = 0u; base + count <= kPtMaxHostVecs; ++base) {
                const uint32_t shifted = mask << base;
                if ((g_pt_vec_alloc_mask & shifted) == 0u) {
                    g_pt_vec_alloc_mask |= shifted;
                    out_base_idx = base;
                    return true;
                }
            }
            return false;
        }

        void krnl_pt_free_host_vecs(uint32_t base_idx, uint32_t count) noexcept {
            if (count == 0u || base_idx >= kPtMaxHostVecs || base_idx + count > kPtMaxHostVecs)
                return;
            const uint32_t mask = ((count == 32u) ? UINT32_MAX : ((UINT32_C(1) << count) - 1u)) << base_idx;
            g_pt_vec_alloc_mask &= ~mask;
            __atomic_fetch_and(&g_pt_pending_irqs, ~mask, __ATOMIC_RELEASE);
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
            const uint32_t addr = UINT32_C(0x80000000) | (static_cast<uint32_t>(bus) << 16) |
                                  (static_cast<uint32_t>(dev & 31u) << 11) |
                                  (static_cast<uint32_t>(fn & 7u) << 8) | static_cast<uint32_t>(off & 0xfcu);
            uint32_t out = 0xffffffffu;
            __asm__ volatile("outl %0, %1" ::"a"(addr), "Nd"(static_cast<uint16_t>(0xcf8u)));
            __asm__ volatile("inl %1, %0" : "=a"(out) : "Nd"(static_cast<uint16_t>(0xcfcu)));
            return out;
        }

        void krnl_pci_cfg_write32(void *, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t val) noexcept {
            const uint32_t addr = UINT32_C(0x80000000) | (static_cast<uint32_t>(bus) << 16) |
                                  (static_cast<uint32_t>(dev & 31u) << 11) |
                                  (static_cast<uint32_t>(fn & 7u) << 8) | static_cast<uint32_t>(off & 0xfcu);
            __asm__ volatile("outl %0, %1" ::"a"(addr), "Nd"(static_cast<uint16_t>(0xcf8u)));
            __asm__ volatile("outl %0, %1" ::"a"(val), "Nd"(static_cast<uint16_t>(0xcfcu)));
        }

        void krnl_pci_cfg_write16(void *, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint16_t val) noexcept {
            const uint32_t addr = UINT32_C(0x80000000) | (static_cast<uint32_t>(bus) << 16) |
                                  (static_cast<uint32_t>(dev & 31u) << 11) |
                                  (static_cast<uint32_t>(fn & 7u) << 8) | static_cast<uint32_t>(off & 0xfcu);
            __asm__ volatile("outl %0, %1" ::"a"(addr), "Nd"(static_cast<uint16_t>(0xcf8u)));
            __asm__ volatile("outw %0, %1" ::"a"(val), "Nd"(static_cast<uint16_t>(0xcfcu + (off & 2u))));
        }

        constexpr krnl::pci::pci_cfg_ops kHostPciConfig{
            nullptr, krnl_pci_cfg_read32, krnl_pci_cfg_write32, krnl_pci_cfg_write16};

        struct pci_slot {
            alignas(krnl::pci::function) unsigned char storage[sizeof(krnl::pci::function)];
            krnl::pci::function *hardware{};
            krnl::pci::mmio_obs observations{};
            bool assigned{};
            bool rollback_pending{};
            bool hw_quiesced{};
            uint16_t bdf{};
            pt_device pt{};
            pt_bar_routes *guest_bars{};
            volatile uint8_t *bar_host_va[6]{};
            uint32_t host_vec_base_idx{};
            uint32_t irq_count{};
        };

        constinit pci_slot g_pci_slots[devmgr::kMaxGuestSlots]{};
        // host_dma_enable can fail after installing a partial root, before the
        // first map callback returns. Keep this debt independent of range receipts.
        constinit bool g_root_retry{};

        bool isolation_pending() noexcept {
            if (g_root_retry)
                return true;
            for (const auto &slot : g_pci_slots)
                if (slot.rollback_pending || (slot.hardware && slot.hardware->dma().quarantined()))
                    return true;
            return false;
        }

        bool accessible(const pci_slot &slot) noexcept {
            return slot.assigned && slot.hardware && slot.hardware->dma().bound() && !isolation_pending();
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

        bool krnl_pt_bar_mmio(void *ctx, uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept {
            auto *slot = static_cast<pci_slot *>(ctx);
            if (!slot || !accessible(*slot))
                return false;
            const auto ops = krnl_make_slot_cfg_ops(*slot);
            return slot->pt.handle_bar_mmio(gpa, width, write, val, ops);
        }

        constexpr dev_ops kKernelPtBarMmioOps{.mmio = krnl_pt_bar_mmio};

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

        bool krnl_pt_quiesce_slot_and_free_irqs(pci_slot &slot) noexcept {
            if (!krnl_withdraw_slot_guest_bars(slot))
                return false;
            if (!slot.hw_quiesced) {
                if (!slot.hardware->quiesce())
                    return false;
                slot.hw_quiesced = true;
            }
            if (slot.irq_count > 0u) {
                krnl_pt_free_host_vecs(slot.host_vec_base_idx, slot.irq_count);
                slot.irq_count = 0u;
                slot.host_vec_base_idx = 0u;
            }
            return true;
        }

        size_t krnl_collect_dma_ram_ranges(host_dma_range (&out)[2]) noexcept {
            if (!g_rt.manager || !g_rt.manager->memory())
                return 0u;
            constexpr uint64_t k2M = UINT64_C(0x200000);
            const uint64_t probes[2] = {0u, UINT64_C(0x100000000)};
            size_t count = 0u;
            for (uint64_t base : probes) {
                const auto *r = g_rt.manager->memory()->find(base);
                if (!r || r->kind != region_kind::ram || r->gpa != base || r->size == 0u ||
                    (r->gpa & (k2M - 1u)) != 0u || (r->size & (k2M - 1u)) != 0u)
                    continue;
                if (r->backing.kind != backing_kind::pages || !r->backing.context)
                    continue;
                const auto *pages = static_cast<const uint64_t *>(r->backing.context);
                const size_t page_count = static_cast<size_t>(r->size / 4096u);
                if (page_count == 0u || (page_count & 511u) != 0u || pages[0] == 0u)
                    continue;
                out[count++] = {r->gpa, pages, page_count};
            }
            return count;
        }

        pci_slot *find_owner(uint16_t bdf) noexcept {
            for (auto &slot : g_pci_slots)
                if (slot.hardware && slot.hardware->held() && slot.bdf == bdf)
                    return &slot;
            return nullptr;
        }

        // VT-d installs all authorized RAM ranges together. Derive membership
        // from successful per-function mappings, excluding flush-only records.
        // Rebuild only after all users of the previous root have stopped DMA.
        bool rebuild_root(pci_slot &changed, bool add, const host_dma_range (&ranges)[2], size_t n) noexcept {
            if (!changed.hw_quiesced || g_rt.running || (add && g_root_retry))
                return false;
            host_dma_device devices[devmgr::kMaxGuestSlots]{};
            unsigned count = 0;
            for (const auto &slot : g_pci_slots) {
                if (&slot == &changed ? !add : !slot.hardware || !slot.hardware->dma().mapped_count())
                    continue;
                if (!slot.hw_quiesced)
                    return false;
                const auto bdf = slot.hardware->bdf();
                devices[count++] = {bdf.bus, bdf.dev, bdf.fn};
            }
            if (count && (!n || n > 2 || !g_rt.acpi_rsdp))
                return false;
            g_root_retry = true;
            if (host_dma_active() && !host_dma_disable())
                return false;
            if (count && !host_dma_enable(g_rt.acpi_rsdp, devices, count, ranges, n))
                return false;
            g_root_retry = false;
            return true;
        }

        bool remove_from_root(pci_slot &slot) noexcept {
            host_dma_range ranges[2]{};
            const auto count = krnl_collect_dma_ram_ranges(ranges);
            return rebuild_root(slot, false, ranges, count);
        }

        bool krnl_iommu_map_dma(void *, uint16_t bdf, uint64_t gpa, uint64_t hpa, uint64_t size,
                                unsigned perms) noexcept {
            auto *slot = find_owner(bdf);
            if (!slot || !slot->hw_quiesced || slot->rollback_pending || g_root_retry || perms != 3u ||
                !host_dma_device_supported(g_rt.acpi_rsdp, static_cast<uint8_t>(bdf >> 8),
                    static_cast<uint8_t>((bdf >> 3) & 31u), static_cast<uint8_t>(bdf & 7u)))
                return false;
            host_dma_range ranges[2]{};
            const size_t range_count = krnl_collect_dma_ram_ranges(ranges);
            if (range_count == 0u)
                return false;
            bool matched = false;
            for (size_t i = 0u; i < range_count; ++i) {
                if (ranges[i].iova == gpa &&
                    static_cast<uint64_t>(ranges[i].page_count) * 4096u == size &&
                    ranges[i].pages[0] == hpa) {
                    matched = true;
                    break;
                }
            }
            if (!matched)
                return false;
            return slot->hardware->dma().mapped_count() ? host_dma_active() :
                   rebuild_root(*slot, true, ranges, range_count);
        }

        bool krnl_iommu_unmap_dma(void *, uint16_t bdf, uint64_t gpa, uint64_t size) noexcept {
            auto *slot = find_owner(bdf);
            if (!slot || !slot->hw_quiesced || !size || ((size | gpa) & 4095u))
                return false;
            const size_t mapped = slot->hardware->dma().mapped_count();
            if (mapped > 1u)
                return true; // The last range removes this BDF from the shared root.
            return mapped == 1u && remove_from_root(*slot);
        }

        bool krnl_iommu_flush_iotlb(void *, uint16_t bdf) noexcept {
            return host_dma_flush_iotlb(bdf);
        }

        // Both partial acquisition and final revocation follow the same order.
        // Keep the owner reachable until the last dependent resource is gone.
        bool release_slot(pci_slot &slot) noexcept {
            slot.rollback_pending = true;
            if (!krnl_pt_quiesce_slot_and_free_irqs(slot) || !slot.hardware->dma().drain())
                return false;
            if (g_root_retry && !remove_from_root(slot))
                return false;
            if (!krnl_finish_slot_guest_bars(slot, !slot.assigned))
                return false;
            if (!slot.hardware->restore()) {
                slot.hw_quiesced = false;
                return false;
            }
            slot.hardware->~function();
            slot.hardware = nullptr;
            for (auto &va : slot.bar_host_va)
                va = nullptr;
            slot.pt.reset_guest_state();
            slot.pt.guest_pci_slot = 0u;
            slot.assigned = slot.rollback_pending = slot.hw_quiesced = false;
            slot.bdf = 0;
            return true;
        }

        bool krnl_dev_assign(void *, uint16_t bdf, uint8_t gslot, uint16_t &irqs_out) noexcept {
            if (gslot >= devmgr::kMaxGuestSlots || !g_rt.manager || !g_rt.manager->memory() || g_rt.acpi_rsdp == 0u)
                return false;
            auto &slot = g_pci_slots[gslot];
            if (slot.hardware || slot.guest_bars || isolation_pending() || find_owner(bdf))
                return false;
            const unsigned guest_pci_slot = devmgr::guest_slot(gslot);
            if (guest_pci_slot == 0u || guest_pci_slot >= 32u)
                return false;
            const uint8_t bus = static_cast<uint8_t>(bdf >> 8);
            const uint8_t dev = static_cast<uint8_t>((bdf >> 3) & 31u);
            const uint8_t fn = static_cast<uint8_t>(bdf & 7u);
            if (!host_dma_device_supported(g_rt.acpi_rsdp, bus, dev, fn))
                return false;
            auto *hw = ::new (slot.storage) krnl::pci::function();
            if (hw->acquire({0u, bus, dev, fn}, kHostPciConfig) != hv_status::ok) {
                hw->~function();
                return false;
            }
            slot.hardware = hw;
            slot.bdf = bdf;
            slot.observations = {};
            slot.observations.is_nvme = (hw->read32(8u) >> 8) == 0x010802u;
            const auto msi_cap = hw->msi_cap();
            const auto msix_cap = hw->msix_cap();
            auto abort_early = [&]() noexcept -> bool {
                (void)release_slot(slot); // Refusal leaves rollback_pending set for REAP.
                return false;
            };
            if (!hw->quiesce())
                return abort_early();
            slot.hw_quiesced = true;
            krnl::pci::probed_bar probed[6]{};
            if (!hw->probe_bars(probed))
                return abort_early();

            /* The platform maps host BARs. This VM owns guest placement and registration. */
            auto &guest_bars = g_rt.manager->guest_bar_routes();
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
                    krnl::page::ref().mmio(probed[i].host, probed[i].size).get());
                if (!va)
                    return abort_early();
                slot.bar_host_va[i] = va;
                if (!guest_bars.expose(slot.pt, i, probed[i].host, probed[i].size, probed[i].flags, probed[i].wide))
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
                    msix_usable = true;
                    slot.pt.msix_phys_count = layout.phys_count;
                    slot.pt.msix_table_bar = tbar;
                    slot.pt.msix_table_off = toff;
                    table = reinterpret_cast<volatile uint32_t *>(slot.bar_host_va[tbar] + toff);
                    req_irqs = layout.irq_count;
                } else if (msi_cap == 0u) {
                    return abort_early();
                }
            }
            const bool msi_64bit = hw->msi_64bit();
            const auto slot_cfg_ops = krnl_make_slot_cfg_ops(slot);
            slot.pt.configure_caps(msi_cap, msix_cap, msi_64bit, msix_usable, slot_cfg_ops);

            uint32_t vec_base_idx = 0u;
            if (!krnl_pt_alloc_host_vecs(req_irqs, vec_base_idx))
                return abort_early();
            slot.host_vec_base_idx = vec_base_idx;
            slot.irq_count = req_irqs;
            if (!krnl_pt_ensure_host_irqs())
                return abort_early();

            host_dma_range ranges[2]{};
            const size_t range_count = krnl_collect_dma_ram_ranges(ranges);
            if (!range_count || (msix_usable && !hw->prepare_msix(table, layout)))
                return abort_early();
            const krnl::pci::iommu_ops iops{nullptr, krnl_iommu_map_dma, krnl_iommu_unmap_dma, krnl_iommu_flush_iotlb};
            for (size_t i = 0u; i < range_count; ++i) {
                const uint64_t span_size = static_cast<uint64_t>(ranges[i].page_count) * 4096u;
                const uint64_t first_hpa = ranges[i].pages[0];
                if (hw->dma().bind(iops, ranges[i].iova, first_hpa, span_size, 3u) != hv_status::ok)
                    return abort_early();
            }
            slot.pt.guest_pci_slot = static_cast<uint8_t>(guest_pci_slot);
            slot.assigned = true;
            slot.rollback_pending = false;
            irqs_out = static_cast<uint16_t>(req_irqs);
            return true;
        }

        free_rc krnl_dev_try_revoke(void *, uint16_t bdf, uint8_t gslot) noexcept {
            if (gslot >= devmgr::kMaxGuestSlots)
                return free_rc::ok;
            auto &slot = g_pci_slots[gslot];
            if ((!slot.assigned && !slot.rollback_pending) || slot.bdf != bdf)
                return free_rc::ok;
            return release_slot(slot) ? free_rc::ok : free_rc::retry;
        }

    }  // namespace

    bool krnl_host_has_iommu() noexcept {
        constexpr unsigned bdf = SYLE_PLATFORM_IOMMU_BDF;
        return bdf <= 0xffffu && host_dma_device_supported(g_rt.acpi_rsdp, static_cast<uint8_t>(bdf >> 8),
                                                          static_cast<uint8_t>((bdf >> 3) & 31u),
                                                          static_cast<uint8_t>(bdf & 7u));
    }

    dev_backend_ops krnl_dev_backend_ops() noexcept {
        return {krnl_dev_assign, krnl_dev_try_revoke};
    }

    void krnl_scan_and_register_pci() noexcept {
        if (!g_rt.manager || g_rt.acpi_rsdp == 0u || g_rt.manager->dev().registered_count() != 0u)
            return;
        struct host_block_controller boot_ctrl{};
        const bool has_boot_ctrl = host_block_boot_controller(&boot_ctrl);
        dev_desc found[devmgr::kMaxDevs]{};
        unsigned found_cnt = 0u;
        g_rt.pt_candidate_count = 0u;
        for (uint8_t dev = 0u; dev < 32u && found_cnt < devmgr::kMaxDevs; ++dev) {
            const uint32_t id = krnl_pci_cfg_read32(nullptr, 0u, dev, 0u, 0x00u);
            if (id == 0xffffffffu || (id & 0xffffu) == 0xffffu)
                continue;
            const uint16_t bdf = static_cast<uint16_t>(static_cast<uint16_t>(dev) << 3);
            const uint32_t cls = krnl_pci_cfg_read32(nullptr, 0u, dev, 0u, 0x08u) >> 8;
            const uint8_t hdr = static_cast<uint8_t>((krnl_pci_cfg_read32(nullptr, 0u, dev, 0u, 0x0cu) >> 16) & 0x7fu);
            const bool has_msi_or_msix = krnl::pci::find_cap(kHostPciConfig, 0, dev, 0, 5) ||
                                         krnl::pci::find_cap(kHostPciConfig, 0, dev, 0, 0x11);
            devmgr::pci_candidate cand{};
            cand.bus = 0u;
            cand.dev = dev;
            cand.fn = 0u;
            cand.header_type = hdr;
            cand.class_code = cls;
            cand.is_host_boot_controller =
                devmgr::is_boot_bdf(has_boot_ctrl, boot_ctrl.bus, boot_ctrl.device, boot_ctrl.function, bdf) ||
                (!has_boot_ctrl && ((cls >> 16) == 0x01u));
            cand.has_msi_or_msix = has_msi_or_msix;
            cand.dma_supported = host_dma_device_supported(g_rt.acpi_rsdp, 0u, dev, 0u);
            const auto owner = devmgr::classify_device(
                cand, g_rt.pt_candidate_count, devmgr::kMaxGuestSlots, g_rt.pt_candidate_count, kPtMaxHostVecs);
            dev_desc d{};
            d.bdf = bdf;
            d.hdr_type = hdr;
            d.cls = cls;
            if (cand.is_host_boot_controller)
                d.flags |= dev_desc::kFlagBoot;
            if (has_msi_or_msix)
                d.flags |= dev_desc::kFlagMsi;
            if (cand.dma_supported)
                d.flags |= dev_desc::kFlagDma;
            if (owner != devmgr::pci_owner::guest) {
                d.flags |= dev_desc::kFlagHostReserved;
            } else if (g_rt.pt_candidate_count < devmgr::kMaxGuestSlots) {
                g_rt.pt_candidate_bdfs[g_rt.pt_candidate_count++] = d.bdf;
            }
            found[found_cnt++] = d;
        }
        if (found_cnt > 0u)
            (void)g_rt.manager->dev().reg(found, found_cnt);
    }

    bool krnl_pt_has_pending_rollback() noexcept {
        for (const auto &slot : g_pci_slots)
            if (slot.hardware || slot.rollback_pending)
                return true;
        return g_root_retry;
    }

    bool krnl_assign_guest_pci_devices() noexcept {
        if (!g_rt.manager || g_rt.acpi_rsdp == 0u || g_rt.pt_candidate_count == 0u)
            return true;
        if (krnl_pt_has_pending_rollback())
            return false;
        if (!g_rt.manager->guest_bar_routes().reset_if_empty())
            return false;
        for (uint32_t i = 0u; i < g_rt.pt_candidate_count && g_rt.pt_grant_count < devmgr::kMaxGuestSlots; ++i) {
            pt_grant grant{};
            if (g_rt.manager->dev().assign(1u, g_rt.pt_candidate_bdfs[i], grant)) {
                g_rt.pt_grants[g_rt.pt_grant_count++] = grant;
            } else if (g_rt.pt_grant_count > 0u || host_dma_active() || krnl_pt_has_pending_rollback()) {
                return false;
            }
        }
        if (g_rt.pt_grant_count > 0u && !g_rt.pci_cfg_registered) {
            if (!g_rt.manager->bus_devs().register_pio(0xcf8u, 4u, &g_rt, &krnl_pci_cfg_ops()))
                return false;
            if (!g_rt.manager->bus_devs().register_pio(0xcfcu, 4u, &g_rt, &krnl_pci_cfg_data_ops())) {
                (void)g_rt.manager->bus_devs().unregister_pio(0xcf8u, 4u, &g_rt);
                return false;
            }
            g_rt.pci_cfg_registered = true;
        }
        return true;
    }

    void krnl_snapshot_stopped_pci_devices() noexcept {
        if (g_rt.pt_grant_count == 0u)
            return;
        g_rt.pt_stopped_count = g_rt.pt_grant_count;
        for (uint32_t i = 0u; i < g_rt.pt_grant_count && i < devmgr::kMaxGuestSlots; ++i) {
            const uint16_t bdf = g_rt.pt_grants[i].bdf;
            const uint8_t gslot = g_rt.pt_grants[i].gslot;
            g_rt.pt_stopped_bdfs[i] = bdf;
            g_rt.pt_stopped_states[i] = {};
            if (gslot < devmgr::kMaxGuestSlots && g_pci_slots[gslot].assigned &&
                g_pci_slots[gslot].bdf == bdf) {
                g_rt.pt_stopped_states[i] = g_pci_slots[gslot].pt.snapshot_guest_state(bdf);
            }
        }
    }

    bool krnl_restore_stopped_pci_devices() noexcept {
        if (!g_rt.pt_revoked_on_stop)
            return true;
        if (!g_rt.manager || g_rt.acpi_rsdp == 0u || g_rt.pt_stopped_count == 0u) {
            g_rt.pt_revoked_on_stop = false;
            g_rt.pt_stopped_count = 0u;
            return true;
        }
        if (krnl_pt_has_pending_rollback() || g_rt.manager->dev().has_retained(0u))
            return false;
        if (!g_rt.manager->guest_bar_routes().reset_if_empty())
            return false;
        for (uint32_t i = 0u; i < g_rt.pt_stopped_count; ++i) {
            pt_grant grant{};
            if (!g_rt.manager->dev().assign(1u, g_rt.pt_stopped_bdfs[i], grant)) {
                (void)krnl_revoke_guest_pci_devices(0u);
                return false;
            }
            g_rt.pt_grants[g_rt.pt_grant_count++] = grant;
        }
        if (g_rt.pt_grant_count > 0u && !g_rt.pci_cfg_registered) {
            if (!g_rt.manager->bus_devs().register_pio(0xcf8u, 4u, &g_rt, &krnl_pci_cfg_ops()) ||
                !g_rt.manager->bus_devs().register_pio(0xcfcu, 4u, &g_rt, &krnl_pci_cfg_data_ops())) {
                (void)g_rt.manager->bus_devs().unregister_pio(0xcf8u, 4u, &g_rt);
                (void)krnl_revoke_guest_pci_devices(0u);
                return false;
            }
            g_rt.pci_cfg_registered = true;
        }
        /* Replay Guest Command & MSI/MSI-X programming AFTER all shared VT-d devices are attached. */
        for (uint32_t i = 0u; i < g_rt.pt_grant_count && i < g_rt.pt_stopped_count; ++i) {
            const uint8_t gslot = g_rt.pt_grants[i].gslot;
            const auto &st = g_rt.pt_stopped_states[i];
            if (gslot < devmgr::kMaxGuestSlots && g_pci_slots[gslot].assigned &&
                st.valid && st.bdf == g_pci_slots[gslot].bdf) {
                const auto ops = krnl_make_slot_cfg_ops(g_pci_slots[gslot]);
                g_pci_slots[gslot].pt.apply_guest_state(st, ops);
            }
        }
        for (uint32_t i = 0u; i < g_rt.pt_stopped_count; ++i)
            g_rt.pt_stopped_states[i] = {};
        g_rt.pt_revoked_on_stop = false;
        g_rt.pt_stopped_count = 0u;
        return true;
    }

    bool krnl_revoke_guest_pci_devices(uint64_t vm_id) noexcept {
        if (!g_rt.manager)
            return true;
        /* Phase 1: quiesce ALL assigned/pending devices BEFORE unbinding shared VT-d domain
         * or freeing host IRQ vectors. */
        bool ok = true;
        for (uint8_t s = 0u; s < devmgr::kMaxGuestSlots; ++s) {
            auto &slot = g_pci_slots[s];
            if (!slot.assigned && !slot.rollback_pending)
                continue;
            slot.rollback_pending = true;
            if (!krnl_pt_quiesce_slot_and_free_irqs(slot))
                ok = false;
        }
        if (!ok)
            return false;
        /* Phase 2: revoke grants, reap retained devices, and retry any partial rollbacks. */
        while (g_rt.pt_grant_count > 0u) {
            auto grant = g_rt.pt_grants[--g_rt.pt_grant_count];
            g_rt.pt_grants[g_rt.pt_grant_count] = {};
            if (!g_rt.manager->dev().try_revoke(1u, grant))
                ok = false;
        }
        if (!g_rt.manager->dev().reap(vm_id))
            ok = false;
        for (uint8_t s = 0u; s < devmgr::kMaxGuestSlots; ++s) {
            auto &slot = g_pci_slots[s];
            if (slot.assigned || !slot.rollback_pending)
                continue;
            if (krnl_dev_try_revoke(nullptr, slot.bdf, s) != free_rc::ok)
                ok = false;
        }
        if (ok && !g_rt.manager->dev().has_retained(vm_id) && !krnl_pt_has_pending_rollback()) {
            if (host_dma_active() && !host_dma_disable())
                ok = false;
        }
        if (ok && !g_rt.manager->guest_bar_routes().reset_if_empty())
            ok = false;
        return ok && !g_rt.manager->dev().has_retained(vm_id) && !krnl_pt_has_pending_rollback() && !host_dma_active();
    }

    void krnl_pt_deliver_pending_irqs() noexcept {
        if (!g_rt.manager || g_rt.vcpu_count == 0u)
            return;
        uint32_t pend = __atomic_exchange_n(&g_pt_pending_irqs, 0u, __ATOMIC_ACQ_REL);
        if (pend == 0u)
            return;
        for (uint32_t idx = 0u; idx < kPtMaxHostVecs && pend != 0u; ++idx) {
            if ((pend & (UINT32_C(1) << idx)) == 0u)
                continue;
            pend &= ~(UINT32_C(1) << idx);
            for (uint8_t s = 0u; s < devmgr::kMaxGuestSlots; ++s) {
                const auto &slot = g_pci_slots[s];
                if (!accessible(slot) || slot.irq_count == 0u ||
                    idx < slot.host_vec_base_idx || idx >= slot.host_vec_base_idx + slot.irq_count)
                    continue;
                const uint32_t local_irq = idx - slot.host_vec_base_idx;
                uint64_t g_addr = 0u;
                uint32_t g_data = 0u;
                if (slot.pt.resolve_guest_irq(local_irq, g_addr, g_data)) {
                    const uint8_t gvec = static_cast<uint8_t>(g_data & 0xffu);
                    const uint32_t dst_apic = static_cast<uint32_t>((g_addr >> 12) & 0xffu);
                    const uint32_t dst_vcpu = (dst_apic < g_rt.vcpu_count) ? dst_apic : 0u;
                    if (gvec >= 0x10u) {
                        (void)g_rt.manager->inject_msi(dst_vcpu, gvec);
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

    io_status krnl_pt_guest_pci_cfg(uint8_t dev_fn, unsigned reg_off, uint8_t width, bool write, uint64_t &val) noexcept {
        if (reg_off >= 256u || (width != 1u && width != 2u && width != 4u))
            return io_status::rejected;
        if ((dev_fn & 7u) != 0u) {
            if (!write)
                val = (width == 1u) ? 0xffu : (width == 2u) ? 0xffffu : UINT32_C(0xffffffff);
            return io_status::ok;
        }
        const uint8_t pci_dev = static_cast<uint8_t>(dev_fn >> 3);
        pci_slot *slot = nullptr;
        for (uint8_t s = 0u; s < devmgr::kMaxGuestSlots; ++s) {
            if (g_pci_slots[s].assigned && g_pci_slots[s].pt.guest_pci_slot == pci_dev) {
                slot = &g_pci_slots[s];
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
        return slot->pt.handle_cfg_rw(reg_off, width, write, val, ops) ? io_status::ok : io_status::fault;
    }

}  // namespace syle::mach::detail_rt
#endif
