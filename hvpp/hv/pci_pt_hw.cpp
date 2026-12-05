#include "pci_pt_hw.hpp"

namespace syle::pci_pt_hw {
    namespace {
        constexpr uint32_t nvme_offsets[SYLE_PCI_PT_NVME_OBS_COUNT] = {0, 4, 8, 0x14, 0x1c, 0x24, 0x28, 0x2c, 0x30, 0x34};
    }

    uint8_t find_cap(const syle_pci_pt_cfg_ops &ops, void *ctx,
                     uint8_t bus, uint8_t dev, uint8_t fn, uint8_t cap_id) noexcept {
        if (!ops.read32 || !(ops.read32(ctx, bus, dev, fn, 4u) & 0x00100000u))
            return 0;
        auto ptr = static_cast<uint8_t>(ops.read32(ctx, bus, dev, fn, 0x34u) & 0xfcu);
        for (unsigned n = 0; ptr >= 0x40u && n < 48u; ++n) {
            const uint32_t hdr = ops.read32(ctx, bus, dev, fn, ptr);
            if ((hdr & 0xffu) == cap_id)
                return ptr;
            ptr = static_cast<uint8_t>((hdr >> 8) & 0xfcu);
        }
        return 0;
    }

    void wake_to_d0(const syle_pci_pt_cfg_ops &ops, void *ctx, uint8_t bus, uint8_t dev, uint8_t fn) noexcept {
        if (!ops.write16)
            return;
        const uint8_t pm = find_cap(ops, ctx, bus, dev, fn, 1u);
        if (!pm || pm > 0xf8u)
            return;
        const uint8_t offset = pm + 4u;
        const auto pmcsr = static_cast<uint16_t>(ops.read32(ctx, bus, dev, fn, offset));
        if ((pmcsr & 3u) != 0u) {
            ops.write16(ctx, bus, dev, fn, offset, static_cast<uint16_t>(pmcsr & ~3u));
            for (unsigned i = 0; i < 200000u; ++i)
                __asm__ volatile("pause" ::: "memory");
        }
    }

    bool xhci_clean_reset(volatile uint8_t *base, uint32_t bar_size) noexcept {
        if (!base || bar_size < 0x20u) return false;
        uint8_t caplen = base[0];
        uint32_t hccparams1 = *reinterpret_cast<volatile uint32_t *>(base + 0x10u);
        uint32_t xecp = (hccparams1 >> 16) * 4u;
        for (unsigned n = 0; xecp && xecp + 8u <= bar_size && n < 64u; n++) {
            uint32_t v = *reinterpret_cast<volatile uint32_t *>(base + xecp);
            if ((v & 0xffu) == 1u) {
                if (v & (1u << 16)) {
                    *reinterpret_cast<volatile uint32_t *>(base + xecp) = v | (1u << 24);
                    for (unsigned i = 0; i < 2000000u; i++) {
                        if (!(*reinterpret_cast<volatile uint32_t *>(base + xecp) & (1u << 16))) break;
                        __asm__ volatile("pause" ::: "memory");
                    }
                }
                if (*reinterpret_cast<volatile uint32_t *>(base + xecp) & (1u << 16)) return false;
                *reinterpret_cast<volatile uint32_t *>(base + xecp + 4u) = 0u;
                break;
            }
            uint32_t next = ((v >> 8) & 0xffu) * 4u;
            if (!next) break;
            xecp += next;
        }
        if (caplen >= 0x20u && caplen + 0x20u <= bar_size) {
            volatile uint32_t *usbcmd = reinterpret_cast<volatile uint32_t *>(base + caplen);
            volatile uint32_t *usbsts = reinterpret_cast<volatile uint32_t *>(base + caplen + 4u);
            *usbcmd = *usbcmd & ~1u;
            for (unsigned i = 0; i < 2000000u; i++) {
                if (*usbsts & 1u) break;
                __asm__ volatile("pause" ::: "memory");
            }
            if (!(*usbsts & 1u)) return false;
            *usbcmd = *usbcmd | 2u; /* HCRST */
            for (unsigned i = 0; i < 5000000u; i++) {
                if (!(*usbcmd & 2u) && !(*usbsts & (1u << 11))) break;
                __asm__ volatile("pause" ::: "memory");
            }
        }
        return caplen >= 0x20u && caplen + 0x20u <= bar_size &&
               !(*reinterpret_cast<volatile uint32_t *>(base + caplen) & 2u) &&
               !(*reinterpret_cast<volatile uint32_t *>(base + caplen + 4u) & (1u << 11));
    }

    bool validate_msix(uint16_t msix_ctrl, uint32_t table_reg, uint32_t pba_reg,
                       const uint64_t bar_sizes[6], const bool bar_has_va[6], unsigned max_msix,
                       unsigned irqs_remaining, syle_pci_pt_msix_layout &out) noexcept {
        if (!bar_sizes || !bar_has_va)
            return false;
        const unsigned phys_count = (msix_ctrl & 0x7ffu) + 1u;
        const unsigned t = table_reg & 7u, p = pba_reg & 7u;
        const uint64_t to = table_reg & ~7u, po = pba_reg & ~7u;
        const uint64_t ts = phys_count * 16u, ps = ((phys_count + 63u) / 64u) * 8u;
        if (t >= 6 || p >= 6 || !bar_has_va[t] || !bar_has_va[p] ||
            to > bar_sizes[t] || ts > bar_sizes[t] - to || po > bar_sizes[p] || ps > bar_sizes[p] - po ||
            (t == p && to < po + ps && po < to + ts))
            return false;
        unsigned irq_count = phys_count < max_msix ? phys_count : max_msix;
        if (irq_count > irqs_remaining)
            irq_count = irqs_remaining;
        if (!irq_count)
            return false;
        out = {table_reg, pba_reg, phys_count, irq_count};
        return true;
    }

    void observe_mmio(syle_pci_pt_mmio_obs &obs, unsigned bar, uint64_t offset, unsigned width, bool write,
                      uint64_t value) noexcept {
        if (write)
            ++obs.mmio_writes;
        else
            ++obs.mmio_reads;
        obs.last_bar = bar;
        obs.last_offset = offset;
        obs.last_width = width;
        obs.last_write = write;
        obs.last_value = value;
        if (!obs.is_nvme || bar || (width != 4u && width != 8u))
            return;
        for (unsigned i = 0; i < SYLE_PCI_PT_NVME_OBS_COUNT; ++i) {
            const uint32_t reg = nvme_offsets[i];
            // CC and queue configuration are writes; CAP/VS/CSTS are reads.
            if (reg < offset || reg - offset > width - 4u || write != (reg >= 0x14u && reg != 0x1cu))
                continue;
            obs.nvme_seen |= 1u << i;
            obs.nvme_values[i] = static_cast<uint32_t>(value >> ((reg - offset) * 8u));
        }
    }

    const uint32_t *nvme_observed_offsets(unsigned *out_count) noexcept {
        if (out_count)
            *out_count = SYLE_PCI_PT_NVME_OBS_COUNT;
        return nvme_offsets;
    }
}

extern "C" {
    uint8_t syle_pci_pt_find_cap(const syle_pci_pt_cfg_ops *ops, void *ctx,
                                 uint8_t bus, uint8_t dev, uint8_t fn, uint8_t cap_id) {
        return ops ? syle::pci_pt_hw::find_cap(*ops, ctx, bus, dev, fn, cap_id) : 0;
    }

    void syle_pci_pt_wake_to_d0(const syle_pci_pt_cfg_ops *ops, void *ctx,
                                uint8_t bus, uint8_t dev, uint8_t fn) {
        if (ops)
            syle::pci_pt_hw::wake_to_d0(*ops, ctx, bus, dev, fn);
    }

    bool syle_pci_pt_xhci_clean_reset(volatile uint8_t *base, uint32_t bar_size) {
        return syle::pci_pt_hw::xhci_clean_reset(base, bar_size);
    }

    bool syle_pci_pt_validate_msix(uint16_t msix_ctrl, uint32_t table_reg, uint32_t pba_reg,
                                   const uint64_t bar_sizes[6], const bool bar_has_va[6],
                                   unsigned max_msix, unsigned irqs_remaining, syle_pci_pt_msix_layout *out) {
        return out && syle::pci_pt_hw::validate_msix(msix_ctrl, table_reg, pba_reg, bar_sizes, bar_has_va,
                                                    max_msix, irqs_remaining, *out);
    }

    void syle_pci_pt_observe_mmio(syle_pci_pt_mmio_obs *obs, unsigned bar, uint64_t offset,
                                 unsigned width, bool write, uint64_t value) {
        if (obs)
            syle::pci_pt_hw::observe_mmio(*obs, bar, offset, width, write, value);
    }

    const uint32_t *syle_pci_pt_nvme_observed_offsets(unsigned *out_count) {
        return syle::pci_pt_hw::nvme_observed_offsets(out_count);
    }
}
