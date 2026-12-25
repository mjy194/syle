#include "hv_host_runtime.hpp"
#include "devices/platform_policy.h"
#include "../hvpp/hv/hvdev.hpp"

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
            if (g_rt.host_bsp_apic) {
                krnl::cpu::ref().apic_eoi(g_rt.host_bsp_apic);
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
            const bool use_bsp_apic = g_rt.host_topology_ready;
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
            if (g_rt.host_topology_ready)
                return g_rt.host_apic_ids[0];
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

        struct krnl_hvdev_slot {
            struct dma_span {
                uint64_t gpa{};
                uint64_t hpa{};
                uint64_t size{};
            };
            alignas(hvdev) unsigned char storage[sizeof(hvdev)];
            bool constructed{};
            bool assigned{};
            bool rollback_pending{};
            bool hw_quiesced{};
            uint16_t bdf{};
            uint32_t dma_span_count{};
            dma_span dma_spans[hvdev::kMaxDmaMappings]{};
            pt_device pt{};
            pt_bar_routes *guest_bars{};
            volatile uint8_t *bar_host_va[6]{};
            struct saved_msix_entry {
                uint32_t msg_addr_lo{};
                uint32_t msg_addr_hi{};
                uint32_t msg_data{};
                uint32_t vec_ctrl{};
            };
            hvdev::msix_layout msix_layout{};
            volatile uint32_t *msix_table_va{};
            uint64_t msix_unmasked_mask{};
            uint32_t host_vec_base_idx{};
            uint32_t irq_count{};
            hvdev::saved_cfg saved_cfg{};
            saved_msix_entry saved_msix_entries[kPtMaxMsixEntries]{};
            uint32_t saved_msix_vec_ctrl[2048]{};
            uint32_t saved_msix_phys_count{};
            uint32_t saved_msix_irq_count{};
            bool msix_table_dirty{};

            hvdev &get() noexcept {
                if (!constructed) {
                    ::new (storage) hvdev();
                    constructed = true;
                }
                return *__builtin_launder(reinterpret_cast<hvdev *>(storage));
            }
        };

        constinit krnl_hvdev_slot g_krnl_hvdevs[devmgr::kMaxGuestSlots]{};

        struct krnl_dma_bdf_entry {
            uint16_t bdf{};
            uint32_t mappings{};
        };
        constinit krnl_dma_bdf_entry g_krnl_dma_bdfs[devmgr::kMaxGuestSlots]{};
        constinit uint32_t g_krnl_dma_bdf_count = 0u;

        void krnl_pt_sync_slot_irqs(krnl_hvdev_slot &slot) noexcept {
            if (!slot.assigned || slot.irq_count == 0u)
                return;
            const uint32_t host_bsp = krnl_pt_host_bsp_apic_id();
            const uint32_t host_vec = kPtHostVecBase + slot.host_vec_base_idx;
            const uint64_t unmasked = slot.pt.compute_msix_unmasked_mask(slot.irq_count);
            slot.msix_unmasked_mask = unmasked;
            const bool msi_active = slot.pt.is_msi_active();
            if (unmasked != 0u || msi_active)
                slot.hw_quiesced = false;
            slot.get().sync_interrupts(slot.pt.msi_64bit, slot.pt.has_msix ? slot.msix_layout.phys_count : 0u,
                                       slot.pt.has_msix ? slot.msix_table_va : nullptr, host_bsp, host_vec,
                                       slot.irq_count, unmasked, slot.pt.guest_msix_ctrl, msi_active);
        }

        uint32_t krnl_slot_cfg_read32(void *ctx, uint8_t off) noexcept {
            auto *slot = static_cast<krnl_hvdev_slot *>(ctx);
            const uint8_t bus = static_cast<uint8_t>(slot->bdf >> 8);
            const uint8_t dev = static_cast<uint8_t>((slot->bdf >> 3) & 31u);
            const uint8_t fn = static_cast<uint8_t>(slot->bdf & 7u);
            return krnl_pci_cfg_read32(nullptr, bus, dev, fn, off);
        }

        void krnl_slot_cfg_write32(void *ctx, uint8_t off, uint32_t val) noexcept {
            auto *slot = static_cast<krnl_hvdev_slot *>(ctx);
            const uint8_t bus = static_cast<uint8_t>(slot->bdf >> 8);
            const uint8_t dev = static_cast<uint8_t>((slot->bdf >> 3) & 31u);
            const uint8_t fn = static_cast<uint8_t>(slot->bdf & 7u);
            krnl_pci_cfg_write32(nullptr, bus, dev, fn, off, val);
        }

        void krnl_slot_cfg_write16(void *ctx, uint8_t off, uint16_t val) noexcept {
            auto *slot = static_cast<krnl_hvdev_slot *>(ctx);
            const uint8_t bus = static_cast<uint8_t>(slot->bdf >> 8);
            const uint8_t dev = static_cast<uint8_t>((slot->bdf >> 3) & 31u);
            const uint8_t fn = static_cast<uint8_t>(slot->bdf & 7u);
            krnl_pci_cfg_write16(nullptr, bus, dev, fn, off, val);
        }

        void krnl_slot_on_cmd_write(void *ctx, uint16_t cmd) noexcept {
            auto *slot = static_cast<krnl_hvdev_slot *>(ctx);
            if ((cmd & 0x0007u) != 0u)
                slot->hw_quiesced = false;
        }

        void krnl_slot_sync_irqs_cb(void *ctx) noexcept {
            auto *slot = static_cast<krnl_hvdev_slot *>(ctx);
            krnl_pt_sync_slot_irqs(*slot);
        }

        bool krnl_slot_bar_mmio_rw(void *ctx, unsigned bar_idx, uint64_t off, uint8_t width, bool write,
                                   uint64_t &val) noexcept {
            auto *slot = static_cast<krnl_hvdev_slot *>(ctx);
            if (!slot || bar_idx >= 6u || !slot->bar_host_va[bar_idx])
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
            return true;
        }

        pt_host_cfg_ops krnl_make_slot_cfg_ops(krnl_hvdev_slot &slot) noexcept {
            return {&slot, krnl_slot_cfg_read32, krnl_slot_cfg_write32, krnl_slot_cfg_write16,
                    krnl_slot_on_cmd_write, krnl_slot_sync_irqs_cb, krnl_slot_bar_mmio_rw};
        }

        bool krnl_pt_bar_mmio(void *ctx, uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept {
            auto *slot = static_cast<krnl_hvdev_slot *>(ctx);
            if (!slot || !slot->assigned)
                return false;
            const auto ops = krnl_make_slot_cfg_ops(*slot);
            return slot->pt.handle_bar_mmio(gpa, width, write, val, ops);
        }

        constexpr dev_ops kKernelPtBarMmioOps{.mmio = krnl_pt_bar_mmio};

        bool krnl_withdraw_slot_guest_bars(krnl_hvdev_slot &slot) noexcept {
            return !slot.guest_bars || slot.guest_bars->withdraw(slot.pt);
        }

        bool krnl_finish_slot_guest_bars(krnl_hvdev_slot &slot, bool rewind_uncommitted) noexcept {
            if (!slot.guest_bars)
                return true;
            if (!slot.guest_bars->finish(slot.pt, rewind_uncommitted))
                return false;
            slot.guest_bars = nullptr;
            return true;
        }

        void krnl_clear_slot_host_mappings(krnl_hvdev_slot &slot) noexcept {
            for (unsigned i = 0u; i < 6u; ++i)
                slot.bar_host_va[i] = nullptr;
            slot.msix_table_va = nullptr;
        }

        void krnl_save_and_prepare_msix_table(krnl_hvdev_slot &slot) noexcept {
            if (!slot.msix_table_va || slot.msix_layout.phys_count == 0u)
                return;
            const uint32_t phys_n = (slot.msix_layout.phys_count <= 2048u) ? slot.msix_layout.phys_count : 2048u;
            const uint32_t irq_n =
                (slot.msix_layout.irq_count <= kPtMaxMsixEntries) ? slot.msix_layout.irq_count : kPtMaxMsixEntries;
            for (uint32_t i = 0u; i < phys_n; ++i)
                slot.saved_msix_vec_ctrl[i] = slot.msix_table_va[4u * i + 3u];
            for (uint32_t i = 0u; i < irq_n; ++i) {
                slot.saved_msix_entries[i].msg_addr_lo = slot.msix_table_va[4u * i + 0u];
                slot.saved_msix_entries[i].msg_addr_hi = slot.msix_table_va[4u * i + 1u];
                slot.saved_msix_entries[i].msg_data = slot.msix_table_va[4u * i + 2u];
                slot.saved_msix_entries[i].vec_ctrl = slot.saved_msix_vec_ctrl[i];
            }
            slot.saved_msix_phys_count = phys_n;
            slot.saved_msix_irq_count = irq_n;
            slot.msix_table_dirty = true;
            hvdev::prepare_msix(slot.msix_table_va, slot.msix_layout.phys_count);
        }

        bool krnl_restore_msix_table(krnl_hvdev_slot &slot) noexcept {
            if (!slot.msix_table_dirty)
                return true;
            if (!slot.msix_table_va)
                return false;
            for (uint32_t i = 0u; i < slot.saved_msix_irq_count; ++i) {
                slot.msix_table_va[4u * i + 3u] = 1u;
                (void)slot.msix_table_va[4u * i + 3u];
                slot.msix_table_va[4u * i + 0u] = slot.saved_msix_entries[i].msg_addr_lo;
                slot.msix_table_va[4u * i + 1u] = slot.saved_msix_entries[i].msg_addr_hi;
                slot.msix_table_va[4u * i + 2u] = slot.saved_msix_entries[i].msg_data;
                __asm__ volatile("mfence" ::: "memory");
                slot.msix_table_va[4u * i + 3u] = slot.saved_msix_entries[i].vec_ctrl;
                (void)slot.msix_table_va[4u * i + 3u];
            }
            for (uint32_t i = slot.saved_msix_irq_count; i < slot.saved_msix_phys_count; ++i)
                slot.msix_table_va[4u * i + 3u] = slot.saved_msix_vec_ctrl[i];
            if (slot.saved_msix_phys_count > 0u)
                (void)slot.msix_table_va[4u * (slot.saved_msix_phys_count - 1u) + 3u];
            slot.msix_table_dirty = false;
            slot.saved_msix_phys_count = 0u;
            slot.saved_msix_irq_count = 0u;
            return true;
        }

        bool krnl_pt_bdf_is_quiesced(uint16_t bdf) noexcept {
            for (uint8_t s = 0u; s < devmgr::kMaxGuestSlots; ++s) {
                const auto &slot = g_krnl_hvdevs[s];
                if ((slot.assigned || slot.rollback_pending) && slot.bdf == bdf)
                    return slot.hw_quiesced;
            }
            return false;
        }

        bool krnl_pt_quiesce_slot_and_free_irqs(krnl_hvdev_slot &slot) noexcept {
            if (!krnl_withdraw_slot_guest_bars(slot))
                return false;
            if (!slot.hw_quiesced) {
                if (slot.get().quiesce_and_reset() != hv_status::ok)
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
            if (!g_vmm || !g_vmm->memory())
                return 0u;
            constexpr uint64_t k2M = UINT64_C(0x200000);
            const uint64_t probes[2] = {0u, UINT64_C(0x100000000)};
            size_t count = 0u;
            for (uint64_t base : probes) {
                const auto *r = g_vmm->memory()->find(base);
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

        bool krnl_iommu_map_dma(void *, uint16_t bdf, uint64_t gpa, uint64_t hpa, uint64_t size,
                                unsigned perms) noexcept {
            if (size == 0u || perms == 0u ||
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
            for (uint32_t i = 0u; i < g_krnl_dma_bdf_count; ++i) {
                if (g_krnl_dma_bdfs[i].bdf == bdf) {
                    if (!host_dma_active())
                        return false;
                    ++g_krnl_dma_bdfs[i].mappings;
                    return true;
                }
            }
            if (g_krnl_dma_bdf_count >= devmgr::kMaxGuestSlots)
                return false;
            if (host_dma_active()) {
                if (g_rt.running)
                    return false;
                /* Every existing device in the shared VT-d domain must be confirmed quiesced before disabling. */
                for (uint32_t i = 0u; i < g_krnl_dma_bdf_count; ++i) {
                    if (!krnl_pt_bdf_is_quiesced(g_krnl_dma_bdfs[i].bdf))
                        return false;
                }
                if (!host_dma_disable())
                    return false;
            }
            host_dma_device ddevs[devmgr::kMaxGuestSlots]{};
            for (uint32_t i = 0u; i < g_krnl_dma_bdf_count; ++i) {
                const uint16_t b = g_krnl_dma_bdfs[i].bdf;
                ddevs[i] = {static_cast<uint8_t>(b >> 8), static_cast<uint8_t>((b >> 3) & 31u),
                            static_cast<uint8_t>(b & 7u)};
            }
            ddevs[g_krnl_dma_bdf_count] = {static_cast<uint8_t>(bdf >> 8),
                                           static_cast<uint8_t>((bdf >> 3) & 31u),
                                           static_cast<uint8_t>(bdf & 7u)};
            if (!host_dma_enable(g_rt.acpi_rsdp, ddevs, g_krnl_dma_bdf_count + 1u, ranges, range_count))
                return false;
            g_krnl_dma_bdfs[g_krnl_dma_bdf_count++] = {bdf, 1u};
            return true;
        }

        bool krnl_iommu_unmap_dma(void *, uint16_t bdf, uint64_t gpa, uint64_t size) noexcept {
            if (size == 0u || (gpa & 4095u) != 0u || (size & 4095u) != 0u)
                return false;
            uint32_t match = g_krnl_dma_bdf_count;
            for (uint32_t i = 0u; i < g_krnl_dma_bdf_count; ++i) {
                if (g_krnl_dma_bdfs[i].bdf == bdf) {
                    match = i;
                    break;
                }
            }
            if (match == g_krnl_dma_bdf_count) {
                if (g_krnl_dma_bdf_count == 0u && host_dma_active())
                    return krnl_pt_bdf_is_quiesced(bdf) && host_dma_disable();
                return host_dma_flush_iotlb(bdf);
            }
            if (g_krnl_dma_bdfs[match].mappings > 1u) {
                if (!host_dma_flush_iotlb(bdf))
                    return false;
                --g_krnl_dma_bdfs[match].mappings;
                return true;
            }
            /* Final removal uses the quiesced teardown, including its cache
             * invalidation. It may be retrying after translation already
             * stopped, when a normal live-domain flush must not succeed. */
            if (!krnl_pt_bdf_is_quiesced(bdf))
                return false;
            if (g_krnl_dma_bdf_count == 1u) {
                if (host_dma_active() && !host_dma_disable())
                    return false;
                g_krnl_dma_bdfs[0] = {};
                g_krnl_dma_bdf_count = 0u;
                return true;
            }
            /* Non-last device revocation: fail-closed unless VM is stopped AND every remaining
             * device in the shared VT-d domain is already confirmed quiesced. */
            if (g_rt.running || g_rt.acpi_rsdp == 0u)
                return false;
            host_dma_range ranges[2]{};
            const size_t range_count = krnl_collect_dma_ram_ranges(ranges);
            if (range_count == 0u)
                return false;
            host_dma_device remaining[devmgr::kMaxGuestSlots]{};
            uint32_t rem_count = 0u;
            for (uint32_t i = 0u; i < g_krnl_dma_bdf_count; ++i) {
                if (i == match)
                    continue;
                const uint16_t b = g_krnl_dma_bdfs[i].bdf;
                if (!krnl_pt_bdf_is_quiesced(b))
                    return false;
                remaining[rem_count++] = {static_cast<uint8_t>(b >> 8), static_cast<uint8_t>((b >> 3) & 31u),
                                          static_cast<uint8_t>(b & 7u)};
            }
            if (host_dma_active() && !host_dma_disable())
                return false;
            if (!host_dma_enable(g_rt.acpi_rsdp, remaining, rem_count, ranges, range_count))
                return false;
            g_krnl_dma_bdfs[match] = g_krnl_dma_bdfs[g_krnl_dma_bdf_count - 1u];
            g_krnl_dma_bdfs[g_krnl_dma_bdf_count - 1u] = {};
            --g_krnl_dma_bdf_count;
            return true;
        }

        bool krnl_iommu_flush_iotlb(void *, uint16_t bdf) noexcept {
            return host_dma_flush_iotlb(bdf);
        }

        bool krnl_dev_assign(void *, uint16_t bdf, uint8_t gslot, uint16_t &irqs_out) noexcept {
            if (gslot >= devmgr::kMaxGuestSlots || !g_vmm || !g_vmm->memory() || g_rt.acpi_rsdp == 0u)
                return false;
            auto &slot = g_krnl_hvdevs[gslot];
            if (slot.assigned || slot.rollback_pending || slot.guest_bars || slot.get().dma_mapping_count() != 0u ||
                slot.get().iommu_quarantined())
                return false;
            const unsigned guest_pci_slot = devmgr::guest_slot(gslot);
            if (guest_pci_slot == 0u || guest_pci_slot >= 32u)
                return false;
            const uint8_t bus = static_cast<uint8_t>(bdf >> 8);
            const uint8_t dev = static_cast<uint8_t>((bdf >> 3) & 31u);
            const uint8_t fn = static_cast<uint8_t>(bdf & 7u);
            if (!host_dma_device_supported(g_rt.acpi_rsdp, bus, dev, fn))
                return false;
            const pci_bdf pbdf{0u, bus, dev, fn};
            const pci_cfg_ops cfg{nullptr, krnl_pci_cfg_read32, krnl_pci_cfg_write32, krnl_pci_cfg_write16};
            if (slot.get().attach(pbdf, cfg) != hv_status::ok)
                return false;
            const uint8_t msi_cap = slot.get().msi_cap();
            const uint8_t msix_cap = slot.get().msix_cap();
            if (msi_cap == 0u && msix_cap == 0u)
                return false;
            slot.get().save_cfg(slot.saved_cfg);
            auto abort_early = [&]() noexcept -> bool {
                if (!krnl_restore_msix_table(slot) || !krnl_withdraw_slot_guest_bars(slot) ||
                    !krnl_finish_slot_guest_bars(slot, true)) {
                    slot.bdf = bdf;
                    slot.rollback_pending = true;
                    return false;
                }
                krnl_clear_slot_host_mappings(slot);
                slot.msix_layout = {};
                slot.msix_unmasked_mask = 0u;
                slot.pt.reset_guest_state();
                slot.get().restore_cfg(slot.saved_cfg);
                slot.bdf = 0u;
                slot.hw_quiesced = false;
                return false;
            };
            hvdev::probed_bar probed[6]{};
            if (slot.get().probe_bars(probed) != hv_status::ok)
                return abort_early();
            if (slot.get().quiesce_and_reset() != hv_status::ok)
                return abort_early();
            slot.bdf = bdf;
            slot.hw_quiesced = true;

            /* The platform maps host BARs. This VM owns guest placement and registration. */
            auto &guest_bars = g_vmm->guest_bar_routes();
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
            slot.msix_layout = {};
            slot.msix_table_va = nullptr;
            slot.msix_unmasked_mask = 0u;
            slot.pt.reset_guest_state();
            bool msix_usable = false;
            uint32_t req_irqs = 1u;
            if (msix_cap != 0u) {
                const uint16_t msix_ctrl =
                    static_cast<uint16_t>(krnl_pci_cfg_read32(nullptr, bus, dev, fn, msix_cap) >> 16);
                const uint32_t table_reg =
                    krnl_pci_cfg_read32(nullptr, bus, dev, fn, static_cast<uint8_t>(msix_cap + 4u));
                const uint32_t pba_reg =
                    krnl_pci_cfg_read32(nullptr, bus, dev, fn, static_cast<uint8_t>(msix_cap + 8u));
                const uint32_t free_vecs = krnl_pt_free_vec_capacity();
                if (hvdev::validate_msix(msix_ctrl, table_reg, pba_reg, bar_sizes, bar_has_va,
                                         kPtMaxMsixEntries, free_vecs, slot.msix_layout)) {
                    const uint8_t tbar = static_cast<uint8_t>(table_reg & 7u);
                    const uint64_t toff = static_cast<uint64_t>(table_reg & ~7u);
                    msix_usable = true;
                    slot.pt.msix_phys_count = slot.msix_layout.phys_count;
                    slot.pt.msix_table_bar = tbar;
                    slot.pt.msix_table_off = toff;
                    slot.msix_table_va = reinterpret_cast<volatile uint32_t *>(slot.bar_host_va[tbar] + toff);
                    req_irqs = slot.msix_layout.irq_count;
                } else if (msi_cap == 0u) {
                    return abort_early();
                }
            }
            const bool msi_64bit =
                (msi_cap != 0u) && (((krnl_pci_cfg_read32(nullptr, bus, dev, fn, msi_cap) >> 16) & 0x0080u) != 0u);
            const auto slot_cfg_ops = krnl_make_slot_cfg_ops(slot);
            slot.pt.configure_caps(msi_cap, msix_cap, msi_64bit, msix_usable, slot_cfg_ops);

            uint32_t vec_base_idx = 0u;
            if (!krnl_pt_alloc_host_vecs(req_irqs, vec_base_idx))
                return abort_early();
            if (!krnl_pt_ensure_host_irqs()) {
                krnl_pt_free_host_vecs(vec_base_idx, req_irqs);
                return abort_early();
            }

            host_dma_range ranges[2]{};
            const size_t range_count = krnl_collect_dma_ram_ranges(ranges);
            if (range_count == 0u) {
                krnl_pt_free_host_vecs(vec_base_idx, req_irqs);
                return abort_early();
            }
            if (msix_usable)
                krnl_save_and_prepare_msix_table(slot);
            const iommu_ops iops{nullptr, krnl_iommu_map_dma, krnl_iommu_unmap_dma, krnl_iommu_flush_iotlb};
            slot.dma_span_count = 0u;
            for (size_t i = 0u; i < range_count; ++i) {
                const uint64_t span_size = static_cast<uint64_t>(ranges[i].page_count) * 4096u;
                const uint64_t first_hpa = ranges[i].pages[0];
                const size_t before_dma = slot.get().dma_mapping_count();
                if (slot.get().bind_iommu(iops, ranges[i].iova, first_hpa, span_size, 3u) != hv_status::ok) {
                    /* If bind_iommu retained a quarantined mapping inside hvdev, record it in dma_spans too. */
                    if (slot.get().dma_mapping_count() > before_dma &&
                        slot.dma_span_count < hvdev::kMaxDmaMappings) {
                        slot.dma_spans[slot.dma_span_count++] = {ranges[i].iova, first_hpa, span_size};
                    }
                    /* Fail-closed rollback: keep any span that fails to unbind for explicit retry. */
                    while (slot.dma_span_count > 0u) {
                        const auto &sp = slot.dma_spans[slot.dma_span_count - 1u];
                        if (slot.get().unbind_iommu(sp.gpa, sp.size) != hv_status::ok)
                            break;
                        --slot.dma_span_count;
                    }
                    const bool quiesced = (slot.get().quiesce_and_reset() == hv_status::ok);
                    slot.hw_quiesced = quiesced;
                    if (quiesced)
                        krnl_pt_free_host_vecs(vec_base_idx, req_irqs);
                    const bool withdrew = krnl_withdraw_slot_guest_bars(slot);
                    /* An enable that failed before publishing a DMA span may
                     * still own a root transition. Do not forget that lease. */
                    const bool no_unpublished_dma = g_krnl_dma_bdf_count != 0u || !host_dma_active() ||
                        (quiesced && host_dma_disable());
                    if (!withdrew || !quiesced || !no_unpublished_dma ||
                        slot.dma_span_count > 0u || slot.get().dma_mapping_count() > 0u ||
                        slot.get().iommu_quarantined() || !krnl_restore_msix_table(slot) ||
                        !krnl_finish_slot_guest_bars(slot, true)) {
                        slot.bdf = bdf;
                        if (!quiesced) {
                            slot.host_vec_base_idx = vec_base_idx;
                            slot.irq_count = req_irqs;
                        }
                        slot.rollback_pending = true;
                    } else {
                        krnl_clear_slot_host_mappings(slot);
                        slot.msix_layout = {};
                        slot.msix_unmasked_mask = 0u;
                        slot.pt.reset_guest_state();
                        slot.get().restore_cfg(slot.saved_cfg);
                        slot.bdf = 0u;
                        slot.hw_quiesced = false;
                    }
                    return false;
                }
                if (slot.dma_span_count < hvdev::kMaxDmaMappings)
                    slot.dma_spans[slot.dma_span_count++] = {ranges[i].iova, first_hpa, span_size};
            }
            slot.pt.guest_pci_slot = static_cast<uint8_t>(guest_pci_slot);
            slot.host_vec_base_idx = vec_base_idx;
            slot.irq_count = req_irqs;
            slot.assigned = true;
            slot.rollback_pending = false;
            irqs_out = static_cast<uint16_t>(req_irqs);
            return true;
        }

        free_rc krnl_dev_try_revoke(void *, uint16_t bdf, uint8_t gslot) noexcept {
            if (gslot >= devmgr::kMaxGuestSlots)
                return free_rc::ok;
            auto &slot = g_krnl_hvdevs[gslot];
            if ((!slot.assigned && !slot.rollback_pending) || slot.bdf != bdf)
                return free_rc::ok;
            /* Quiesce hardware BEFORE freeing host IRQ vectors or unbinding IOMMU. */
            if (!krnl_pt_quiesce_slot_and_free_irqs(slot))
                return free_rc::retry;
            while (slot.dma_span_count > 0u) {
                const auto &sp = slot.dma_spans[slot.dma_span_count - 1u];
                if (slot.get().unbind_iommu(sp.gpa, sp.size) != hv_status::ok)
                    return free_rc::retry;
                --slot.dma_span_count;
            }
            /* Never clear rollback_pending if hvdev still retains any DMA mapping or quarantine. */
            if (slot.get().dma_mapping_count() != 0u || slot.get().iommu_quarantined())
                return free_rc::retry;
            if (g_krnl_dma_bdf_count == 0u && host_dma_active() && !host_dma_disable())
                return free_rc::retry;
            if (!host_dma_flush_iotlb(bdf))
                return free_rc::retry;
            if (!krnl_restore_msix_table(slot) || !krnl_finish_slot_guest_bars(slot, false))
                return free_rc::retry;
            krnl_clear_slot_host_mappings(slot);
            slot.msix_layout = {};
            slot.msix_unmasked_mask = 0u;
            slot.pt.reset_guest_state();
            slot.get().restore_cfg(slot.saved_cfg);
            slot.assigned = false;
            slot.rollback_pending = false;
            slot.hw_quiesced = false;
            slot.pt.guest_pci_slot = 0u;
            slot.bdf = 0u;
            return free_rc::ok;
        }

    }  // namespace

    pci_cfg_ops krnl_host_pci_cfg_ops() noexcept {
        return {nullptr, krnl_pci_cfg_read32, krnl_pci_cfg_write32, krnl_pci_cfg_write16};
    }

    iommu_ops krnl_host_iommu_ops() noexcept {
        constexpr unsigned bdf = SYLE_PLATFORM_IOMMU_BDF;
        if (bdf > 0xffffu || !host_dma_device_supported(g_rt.acpi_rsdp,
            static_cast<uint8_t>(bdf >> 8), static_cast<uint8_t>((bdf >> 3) & 31u),
            static_cast<uint8_t>(bdf & 7u)))
            return {};
        return {nullptr, krnl_iommu_map_dma, krnl_iommu_unmap_dma, krnl_iommu_flush_iotlb};
    }

    dev_backend_ops krnl_dev_backend_ops() noexcept {
        return {krnl_dev_assign, krnl_dev_try_revoke};
    }

    void krnl_scan_and_register_pci() noexcept {
        if (!g_vmm || g_rt.acpi_rsdp == 0u || g_vmm->dev().registered_count() != 0u)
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
            const uint16_t status = static_cast<uint16_t>(krnl_pci_cfg_read32(nullptr, 0u, dev, 0u, 0x04u) >> 16);
            bool has_msi_or_msix = false;
            if ((status & 0x0010u) != 0u) {
                uint8_t cap = static_cast<uint8_t>(krnl_pci_cfg_read32(nullptr, 0u, dev, 0u, 0x34u) & 0xfcu);
                for (unsigned steps = 0u; cap >= 0x40u && steps < 48u; ++steps) {
                    const uint32_t cv = krnl_pci_cfg_read32(nullptr, 0u, dev, 0u, cap);
                    const uint8_t cid = static_cast<uint8_t>(cv & 0xffu);
                    if (cid == 0x05u || cid == 0x11u) {
                        has_msi_or_msix = true;
                        break;
                    }
                    cap = static_cast<uint8_t>((cv >> 8) & 0xfcu);
                }
            }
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
            (void)g_vmm->dev().reg(found, found_cnt);
    }

    bool krnl_pt_has_pending_rollback() noexcept {
        for (uint8_t s = 0u; s < devmgr::kMaxGuestSlots; ++s) {
            if (g_krnl_hvdevs[s].rollback_pending ||
                (g_krnl_hvdevs[s].constructed &&
                 (g_krnl_hvdevs[s].get().dma_mapping_count() != 0u || g_krnl_hvdevs[s].get().iommu_quarantined())))
                return true;
        }
        return false;
    }

    bool krnl_assign_guest_pci_devices() noexcept {
        if (!g_vmm || g_rt.acpi_rsdp == 0u || g_rt.pt_candidate_count == 0u)
            return true;
        if (krnl_pt_has_pending_rollback())
            return false;
        if (!g_vmm->guest_bar_routes().reset_if_empty())
            return false;
        for (uint32_t i = 0u; i < g_rt.pt_candidate_count && g_rt.pt_grant_count < devmgr::kMaxGuestSlots; ++i) {
            pt_grant grant{};
            if (g_vmm->dev().assign(1u, g_rt.pt_candidate_bdfs[i], grant)) {
                g_rt.pt_grants[g_rt.pt_grant_count++] = grant;
            } else if (g_rt.pt_grant_count > 0u || host_dma_active() || krnl_pt_has_pending_rollback()) {
                return false;
            }
        }
        if (g_rt.pt_grant_count > 0u && !g_rt.pci_cfg_registered) {
            if (!g_vmm->bus_devs().register_pio(0xcf8u, 4u, &g_rt, &krnl_pci_cfg_ops()))
                return false;
            if (!g_vmm->bus_devs().register_pio(0xcfcu, 4u, &g_rt, &krnl_pci_cfg_data_ops())) {
                (void)g_vmm->bus_devs().unregister_pio(0xcf8u, 4u, &g_rt);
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
            if (gslot < devmgr::kMaxGuestSlots && g_krnl_hvdevs[gslot].assigned &&
                g_krnl_hvdevs[gslot].bdf == bdf) {
                g_rt.pt_stopped_states[i] = g_krnl_hvdevs[gslot].pt.snapshot_guest_state(bdf);
            }
        }
    }

    bool krnl_restore_stopped_pci_devices() noexcept {
        if (!g_rt.pt_revoked_on_stop)
            return true;
        if (!g_vmm || g_rt.acpi_rsdp == 0u || g_rt.pt_stopped_count == 0u) {
            g_rt.pt_revoked_on_stop = false;
            g_rt.pt_stopped_count = 0u;
            return true;
        }
        if (krnl_pt_has_pending_rollback() || g_vmm->dev().has_retained(0u))
            return false;
        if (!g_vmm->guest_bar_routes().reset_if_empty())
            return false;
        for (uint32_t i = 0u; i < g_rt.pt_stopped_count; ++i) {
            pt_grant grant{};
            if (!g_vmm->dev().assign(1u, g_rt.pt_stopped_bdfs[i], grant)) {
                (void)krnl_revoke_guest_pci_devices(0u);
                return false;
            }
            g_rt.pt_grants[g_rt.pt_grant_count++] = grant;
        }
        if (g_rt.pt_grant_count > 0u && !g_rt.pci_cfg_registered) {
            if (!g_vmm->bus_devs().register_pio(0xcf8u, 4u, &g_rt, &krnl_pci_cfg_ops()) ||
                !g_vmm->bus_devs().register_pio(0xcfcu, 4u, &g_rt, &krnl_pci_cfg_data_ops())) {
                (void)g_vmm->bus_devs().unregister_pio(0xcf8u, 4u, &g_rt);
                (void)krnl_revoke_guest_pci_devices(0u);
                return false;
            }
            g_rt.pci_cfg_registered = true;
        }
        /* Replay Guest Command & MSI/MSI-X programming AFTER all shared VT-d devices are attached. */
        for (uint32_t i = 0u; i < g_rt.pt_grant_count && i < g_rt.pt_stopped_count; ++i) {
            const uint8_t gslot = g_rt.pt_grants[i].gslot;
            const auto &st = g_rt.pt_stopped_states[i];
            if (gslot < devmgr::kMaxGuestSlots && g_krnl_hvdevs[gslot].assigned &&
                st.valid && st.bdf == g_krnl_hvdevs[gslot].bdf) {
                const auto ops = krnl_make_slot_cfg_ops(g_krnl_hvdevs[gslot]);
                g_krnl_hvdevs[gslot].pt.apply_guest_state(st, ops);
            }
        }
        for (uint32_t i = 0u; i < g_rt.pt_stopped_count; ++i)
            g_rt.pt_stopped_states[i] = {};
        g_rt.pt_revoked_on_stop = false;
        g_rt.pt_stopped_count = 0u;
        return true;
    }

    bool krnl_revoke_guest_pci_devices(uint64_t vm_id) noexcept {
        if (!g_vmm)
            return true;
        /* Phase 1: quiesce ALL assigned/pending devices BEFORE unbinding shared VT-d domain
         * or freeing host IRQ vectors. */
        bool ok = true;
        for (uint8_t s = 0u; s < devmgr::kMaxGuestSlots; ++s) {
            auto &slot = g_krnl_hvdevs[s];
            if (!slot.assigned && !slot.rollback_pending)
                continue;
            if (!krnl_pt_quiesce_slot_and_free_irqs(slot))
                ok = false;
        }
        /* Phase 2: revoke grants, reap retained devices, and retry any partial rollbacks. */
        while (g_rt.pt_grant_count > 0u) {
            auto grant = g_rt.pt_grants[--g_rt.pt_grant_count];
            g_rt.pt_grants[g_rt.pt_grant_count] = {};
            if (!g_vmm->dev().try_revoke(1u, grant))
                ok = false;
        }
        if (!g_vmm->dev().reap(vm_id))
            ok = false;
        for (uint8_t s = 0u; s < devmgr::kMaxGuestSlots; ++s) {
            auto &slot = g_krnl_hvdevs[s];
            if (!slot.rollback_pending)
                continue;
            if (krnl_dev_try_revoke(nullptr, slot.bdf, s) != free_rc::ok)
                ok = false;
        }
        if (ok && !g_vmm->dev().has_retained(vm_id) && !krnl_pt_has_pending_rollback()) {
            if (host_dma_active() && !host_dma_disable())
                ok = false;
        }
        if (ok && !g_vmm->guest_bar_routes().reset_if_empty())
            ok = false;
        return ok && !g_vmm->dev().has_retained(vm_id) && !krnl_pt_has_pending_rollback() && !host_dma_active();
    }

    void krnl_pt_deliver_pending_irqs() noexcept {
        if (!g_vmm || g_rt.vcpu_count == 0u)
            return;
        uint32_t pend = __atomic_exchange_n(&g_pt_pending_irqs, 0u, __ATOMIC_ACQ_REL);
        if (pend == 0u)
            return;
        for (uint32_t idx = 0u; idx < kPtMaxHostVecs && pend != 0u; ++idx) {
            if ((pend & (UINT32_C(1) << idx)) == 0u)
                continue;
            pend &= ~(UINT32_C(1) << idx);
            for (uint8_t s = 0u; s < devmgr::kMaxGuestSlots; ++s) {
                const auto &slot = g_krnl_hvdevs[s];
                if (!slot.assigned || slot.irq_count == 0u ||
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
                        (void)g_vmm->inject_msi(dst_vcpu, gvec);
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
        krnl_hvdev_slot *slot = nullptr;
        for (uint8_t s = 0u; s < devmgr::kMaxGuestSlots; ++s) {
            if (g_krnl_hvdevs[s].assigned && g_krnl_hvdevs[s].pt.guest_pci_slot == pci_dev) {
                slot = &g_krnl_hvdevs[s];
                break;
            }
        }
        if (!slot) {
            if (!write)
                val = (width == 1u) ? 0xffu : (width == 2u) ? 0xffffu : UINT32_C(0xffffffff);
            return io_status::ok;
        }
        const auto ops = krnl_make_slot_cfg_ops(*slot);
        return slot->pt.handle_cfg_rw(reg_off, width, write, val, ops) ? io_status::ok : io_status::fault;
    }

}  // namespace syle::mach::detail_rt
#endif
