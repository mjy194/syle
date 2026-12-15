#include "pci_pt_hw.h"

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

    namespace {
        uint16_t read16(const syle_pci_pt_cfg_ops &ops, void *ctx,
                        uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) noexcept {
            const uint32_t v = ops.read32(ctx, bus, dev, fn, static_cast<uint8_t>(off & 0xfcu));
            return static_cast<uint16_t>(v >> ((off & 2u) * 8u));
        }
    }

    void mask_interrupts(const syle_pci_pt_cfg_ops &ops, void *ctx,
                         uint8_t bus, uint8_t dev, uint8_t fn,
                         uint8_t msi_cap, uint8_t msix_cap) noexcept {
        if (!ops.read32 || !ops.write16)
            return;
        if (msi_cap) {
            const uint8_t off = static_cast<uint8_t>(msi_cap + 2u);
            ops.write16(ctx, bus, dev, fn, off, static_cast<uint16_t>(read16(ops, ctx, bus, dev, fn, off) & ~1u));
        }
        if (msix_cap) {
            const uint8_t off = static_cast<uint8_t>(msix_cap + 2u);
            const uint16_t ctl = read16(ops, ctx, bus, dev, fn, off);
            ops.write16(ctx, bus, dev, fn, off, static_cast<uint16_t>((ctl | 0x4000u) & ~0x8000u));
        }
    }

    void prepare_msix(volatile uint32_t *table, unsigned phys_msix_count) noexcept {
        if (!table || !phys_msix_count)
            return;
        for (unsigned i = 0; i < phys_msix_count; ++i)
            table[4u * i + 3u] = 1u;
        (void)table[4u * (phys_msix_count - 1u) + 3u];
    }

    void sync_interrupts(const syle_pci_pt_cfg_ops &ops, void *ctx,
                         uint8_t bus, uint8_t dev, uint8_t fn,
                         uint8_t msi_cap, bool msi_64bit,
                         uint8_t msix_cap, unsigned phys_msix_count,
                         volatile uint32_t *table,
                         uint32_t host_bsp_apic_id, uint32_t host_vec_base,
                         unsigned irq_count, uint64_t msix_unmasked_mask,
                         uint16_t guest_msix_control, bool msi_active) noexcept {
        if (!ops.read32 || !ops.write32 || !ops.write16)
            return;
        if (msi_cap) {
            const uint8_t off = static_cast<uint8_t>(msi_cap + 2u);
            ops.write16(ctx, bus, dev, fn, off, static_cast<uint16_t>(read16(ops, ctx, bus, dev, fn, off) & ~1u));
        }
        if (msix_cap) {
            const uint8_t off = static_cast<uint8_t>(msix_cap + 2u);
            /* Mask without disabling: preserve hardware pending interrupts. */
            ops.write16(ctx, bus, dev, fn, off, static_cast<uint16_t>(read16(ops, ctx, bus, dev, fn, off) | 0x4000u));
        }
        const uint32_t host_address = 0xfee00000u | (host_bsp_apic_id << 12u);
        if (msix_cap && table) {
            for (unsigned i = 0; i < irq_count; ++i) {
                table[4u * i + 3u] = 1u;
                (void)table[4u * i + 3u];
                table[4u * i] = host_address;
                table[4u * i + 1u] = 0u;
                table[4u * i + 2u] = host_vec_base + i;
                __asm__ volatile("mfence" ::: "memory");
                table[4u * i + 3u] = (i < 64u && ((msix_unmasked_mask >> i) & 1u)) ? 0u : 1u;
                (void)table[4u * i + 3u];
            }
            const uint16_t ctl = static_cast<uint16_t>((phys_msix_count - 1u) | (guest_msix_control & 0xc000u));
            ops.write16(ctx, bus, dev, fn, static_cast<uint8_t>(msix_cap + 2u), ctl);
        }
        if (msi_cap && msi_active) {
            ops.write32(ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 4u), host_address);
            if (msi_64bit)
                ops.write32(ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 8u), 0u);
            ops.write16(ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + (msi_64bit ? 12u : 8u)),
                        static_cast<uint16_t>(host_vec_base));
            const uint16_t ctl = read16(ops, ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 2u));
            if (ctl & 0x100u)
                ops.write32(ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + (msi_64bit ? 16u : 12u)), 0u);
            ops.write16(ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 2u),
                        static_cast<uint16_t>((ctl & ~0x71u) | 1u));
        }
    }

    bool quiesce_device(const syle_pci_pt_cfg_ops &ops, void *ctx,
                        uint8_t bus, uint8_t dev, uint8_t fn,
                        uint8_t msi_cap, uint8_t msix_cap,
                        unsigned max_polls) noexcept {
        if (!ops.read32 || !ops.write16)
            return false;
        mask_interrupts(ops, ctx, bus, dev, fn, msi_cap, msix_cap);
        ops.write16(ctx, bus, dev, fn, 4u, 0x402u);
        if (read16(ops, ctx, bus, dev, fn, 4u) & 4u)
            return false;
        const uint8_t cap = find_cap(ops, ctx, bus, dev, fn, 0x10u);
        if (cap) {
            unsigned poll = 0;
            while (read16(ops, ctx, bus, dev, fn, static_cast<uint8_t>(cap + 10u)) & 0x20u) {
                if (++poll >= max_polls)
                    return false;
                __asm__ volatile("pause" ::: "memory");
            }
        }
        return true;
    }

    namespace {
        bool decode_probed_bar(uint32_t lo, uint32_t hi, uint32_t ml, uint32_t mh,
                               syle_pci_pt_probed_bar &b) noexcept {
            b = syle_pci_pt_probed_bar{};
            const bool io = (lo & 1u) != 0u;
            const bool wide = !io && (lo & 6u) == 4u;
            if (!io && (lo & 6u) && !wide)
                return false;
            uint64_t mask = ml & (io ? ~3u : ~15u);
            if (!mask && (!wide || !mh))
                return true;
            if (wide)
                mask |= static_cast<uint64_t>(mh) << 32u;
            const uint64_t size = wide ? (~mask + 1u) : static_cast<uint32_t>(~static_cast<uint32_t>(mask) + 1u);
            const uint64_t host = (lo & (io ? ~3u : ~15u)) | (wide ? (static_cast<uint64_t>(hi) << 32u) : 0u);
            if (!size || (size & (size - 1u)) || !host || (host & (size - 1u)))
                return false;
            if (io && (size > 0x10000u || host > 0x10000u - size))
                return false;
            if (!io && (size > 0x20000000u || host > UINT64_MAX - size))
                return false;
            b.host = host;
            b.size = size;
            b.flags = lo & (io ? 3u : 15u);
            b.io = io;
            b.wide = wide;
            return true;
        }
    }

    bool probe_bars(const syle_pci_pt_cfg_ops &ops, void *ctx,
                    uint8_t bus, uint8_t dev, uint8_t fn,
                    syle_pci_pt_probed_bar (&out_bars)[6],
                    syle_pci_pt_overlap_fn existing_overlap, void *overlap_ctx) noexcept {
        if (!ops.read32 || !ops.write32)
            return false;
        syle_pci_pt_probed_bar tmp[6]{};
        unsigned present = 0;
        for (unsigned i = 0; i < 6u; ++i) {
            const uint8_t reg = static_cast<uint8_t>(0x10u + 4u * i);
            const uint32_t lo = ops.read32(ctx, bus, dev, fn, reg);
            uint32_t hi = 0;
            const bool wide = !(lo & 1u) && (lo & 6u) == 4u;
            if (wide && i == 5u)
                return false;
            if (wide)
                hi = ops.read32(ctx, bus, dev, fn, static_cast<uint8_t>(reg + 4u));
            ops.write32(ctx, bus, dev, fn, reg, UINT32_MAX);
            if (wide)
                ops.write32(ctx, bus, dev, fn, static_cast<uint8_t>(reg + 4u), UINT32_MAX);
            const uint32_t ml = ops.read32(ctx, bus, dev, fn, reg);
            const uint32_t mh = wide ? ops.read32(ctx, bus, dev, fn, static_cast<uint8_t>(reg + 4u)) : 0u;
            ops.write32(ctx, bus, dev, fn, reg, lo);
            if (wide)
                ops.write32(ctx, bus, dev, fn, static_cast<uint8_t>(reg + 4u), hi);
            auto &b = tmp[i];
            if (!decode_probed_bar(lo, hi, ml, mh, b))
                return false;
            if (b.size) {
                ++present;
                for (unsigned j = 0; j < i; ++j) {
                    const auto &other = tmp[j];
                    if (other.size && !other.high && other.io == b.io &&
                        other.host < b.host + b.size && b.host < other.host + other.size)
                        return false;
                }
                if (existing_overlap && existing_overlap(overlap_ctx, b.io, b.host, b.size))
                    return false;
            }
            if (wide)
                tmp[++i].high = true;
        }
        if (present == 0u)
            return false;
        for (unsigned i = 0; i < 6u; ++i)
            out_bars[i] = tmp[i];
        return true;
    }

    void save_cfg(const syle_pci_pt_cfg_ops &ops, void *ctx,
                  uint8_t bus, uint8_t dev, uint8_t fn,
                  uint8_t msi_cap, uint8_t msix_cap,
                  syle_pci_pt_saved_cfg &out) noexcept {
        out = syle_pci_pt_saved_cfg{};
        if (!ops.read32)
            return;
        out.msi_cap = msi_cap;
        out.msix_cap = msix_cap;
        out.command = read16(ops, ctx, bus, dev, fn, 4u);
        if (msi_cap) {
            out.msi_ctl = read16(ops, ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 2u));
            const bool msi_64bit = (out.msi_ctl & 0x0080u) != 0u;
            out.msi_addr_lo = ops.read32(ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 4u));
            if (msi_64bit)
                out.msi_addr_hi = ops.read32(ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 8u));
            out.msi_data = read16(ops, ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + (msi_64bit ? 12u : 8u)));
            if ((out.msi_ctl & 0x0100u) != 0u)
                out.msi_mask = ops.read32(ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + (msi_64bit ? 16u : 12u)));
        }
        out.msix_ctl = msix_cap ? read16(ops, ctx, bus, dev, fn, static_cast<uint8_t>(msix_cap + 2u)) : 0u;
        out.pm_cap = find_cap(ops, ctx, bus, dev, fn, 1u);
        out.pm_csr = out.pm_cap ? read16(ops, ctx, bus, dev, fn, static_cast<uint8_t>(out.pm_cap + 4u)) : 0u;
    }

    void restore_cfg(const syle_pci_pt_cfg_ops &ops, void *ctx,
                     uint8_t bus, uint8_t dev, uint8_t fn,
                     const syle_pci_pt_saved_cfg &saved) noexcept {
        if (!ops.write16)
            return;
        if (saved.msi_cap) {
            const bool msi_64bit = (saved.msi_ctl & 0x0080u) != 0u;
            /* Disable MSI while restoring address/data/mask so no half-programmed vector fires. */
            ops.write16(ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + 2u),
                        static_cast<uint16_t>(saved.msi_ctl & ~1u));
            if (ops.write32) {
                ops.write32(ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + 4u), saved.msi_addr_lo);
                if (msi_64bit)
                    ops.write32(ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + 8u), saved.msi_addr_hi);
            }
            ops.write16(ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + (msi_64bit ? 12u : 8u)),
                        saved.msi_data);
            if ((saved.msi_ctl & 0x0100u) != 0u && ops.write32)
                ops.write32(ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + (msi_64bit ? 16u : 12u)),
                            saved.msi_mask);
            ops.write16(ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + 2u), saved.msi_ctl);
        }
        if (saved.msix_cap)
            ops.write16(ctx, bus, dev, fn, static_cast<uint8_t>(saved.msix_cap + 2u), saved.msix_ctl);
        ops.write16(ctx, bus, dev, fn, 4u, saved.command);
        /* PME status is W1C; preserve a pending event when restoring controls. */
        if (saved.pm_cap)
            ops.write16(ctx, bus, dev, fn, static_cast<uint8_t>(saved.pm_cap + 4u),
                        static_cast<uint16_t>(saved.pm_csr & ~0x8000u));
    }

    void format_device_status(const syle_pci_pt_status_snapshot &snap,
                              void (*log_text_fn)(const char *),
                              void (*log_hex_fn)(uint64_t)) noexcept {
        if (!log_text_fn || !log_hex_fn)
            return;
        log_text_fn("PCI_PT.STATUS slot="); log_hex_fn(snap.slot);
        log_text_fn(" delivered="); log_hex_fn(snap.delivered_irqs);
        log_text_fn(" vectors="); log_hex_fn(snap.irq_count); log_text_fn("\n");
        log_text_fn("PCI_PT.PROGRESS bdf="); log_hex_fn(snap.bdf);
        log_text_fn(" guest_command="); log_hex_fn(snap.guest_cmd);
        log_text_fn(" host_command_written="); log_hex_fn(snap.host_command);
        log_text_fn(" msi_enabled="); log_hex_fn(snap.guest_msi_en);
        log_text_fn(" msix_control="); log_hex_fn(snap.guest_msix_control);
        log_text_fn(" msix_valid_unmasked="); log_hex_fn(snap.msix_valid_unmasked);
        log_text_fn(" host_received="); log_hex_fn(snap.host_received);
        log_text_fn(" pending="); log_hex_fn(snap.pending);
        log_text_fn(" native_bar_mask="); log_hex_fn(snap.native_bar_mask);
        if (snap.obs) {
            log_text_fn(" trapped_reads="); log_hex_fn(snap.obs->mmio_reads);
            log_text_fn(" trapped_writes="); log_hex_fn(snap.obs->mmio_writes);
            log_text_fn(" last_bar="); log_hex_fn(snap.obs->last_bar);
            log_text_fn(" last_offset="); log_hex_fn(snap.obs->last_offset);
            log_text_fn(" last_width="); log_hex_fn(snap.obs->last_width);
            log_text_fn(" last_write="); log_hex_fn(snap.obs->last_write);
            log_text_fn(" last_value="); log_hex_fn(snap.obs->last_value);
            unsigned nvme_count = 0;
            const uint32_t *offsets = nvme_observed_offsets(&nvme_count);
            if (snap.obs->is_nvme) {
                for (unsigned j = 0; j < nvme_count; ++j) {
                    if (!(snap.obs->nvme_seen & (1u << j)))
                        continue;
                    log_text_fn("PCI_PT.NVME_OBSERVED bdf="); log_hex_fn(snap.bdf);
                    log_text_fn(" offset="); log_hex_fn(offsets[j]);
                    log_text_fn(" value="); log_hex_fn(snap.obs->nvme_values[j]);
                }
            }
        }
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

    void syle_pci_pt_hw_mask_interrupts(const syle_pci_pt_cfg_ops *ops, void *ctx,
                                        uint8_t bus, uint8_t dev, uint8_t fn,
                                        uint8_t msi_cap, uint8_t msix_cap) {
        if (ops)
            syle::pci_pt_hw::mask_interrupts(*ops, ctx, bus, dev, fn, msi_cap, msix_cap);
    }

    void syle_pci_pt_hw_prepare_msix(volatile uint32_t *table, unsigned phys_msix_count) {
        syle::pci_pt_hw::prepare_msix(table, phys_msix_count);
    }

    void syle_pci_pt_hw_sync_interrupts(const syle_pci_pt_cfg_ops *ops, void *ctx,
                                        uint8_t bus, uint8_t dev, uint8_t fn,
                                        uint8_t msi_cap, bool msi_64bit,
                                        uint8_t msix_cap, unsigned phys_msix_count,
                                        volatile uint32_t *table,
                                        uint32_t host_bsp_apic_id, uint32_t host_vec_base,
                                        unsigned irq_count, uint64_t msix_unmasked_mask,
                                        uint16_t guest_msix_control, bool msi_active) {
        if (ops) {
            syle::pci_pt_hw::sync_interrupts(*ops, ctx, bus, dev, fn, msi_cap, msi_64bit,
                                             msix_cap, phys_msix_count, table,
                                             host_bsp_apic_id, host_vec_base, irq_count,
                                             msix_unmasked_mask, guest_msix_control, msi_active);
        }
    }

    bool syle_pci_pt_hw_quiesce_device(const syle_pci_pt_cfg_ops *ops, void *ctx,
                                       uint8_t bus, uint8_t dev, uint8_t fn,
                                       uint8_t msi_cap, uint8_t msix_cap,
                                       unsigned max_polls) {
        return ops && syle::pci_pt_hw::quiesce_device(*ops, ctx, bus, dev, fn, msi_cap, msix_cap, max_polls);
    }

    bool syle_pci_pt_hw_probe_bars(const syle_pci_pt_cfg_ops *ops, void *ctx,
                                   uint8_t bus, uint8_t dev, uint8_t fn,
                                   syle_pci_pt_probed_bar out_bars[6],
                                   syle_pci_pt_overlap_fn existing_overlap, void *overlap_ctx) {
        if (!ops || !out_bars)
            return false;
        syle_pci_pt_probed_bar local[6]{};
        if (!syle::pci_pt_hw::probe_bars(*ops, ctx, bus, dev, fn, local, existing_overlap, overlap_ctx))
            return false;
        for (unsigned i = 0; i < 6u; ++i)
            out_bars[i] = local[i];
        return true;
    }

    void syle_pci_pt_hw_save_cfg(const syle_pci_pt_cfg_ops *ops, void *ctx,
                                 uint8_t bus, uint8_t dev, uint8_t fn,
                                 uint8_t msi_cap, uint8_t msix_cap,
                                 syle_pci_pt_saved_cfg *out) {
        if (ops && out)
            syle::pci_pt_hw::save_cfg(*ops, ctx, bus, dev, fn, msi_cap, msix_cap, *out);
    }

    void syle_pci_pt_hw_restore_cfg(const syle_pci_pt_cfg_ops *ops, void *ctx,
                                    uint8_t bus, uint8_t dev, uint8_t fn,
                                    const syle_pci_pt_saved_cfg *saved) {
        if (ops && saved)
            syle::pci_pt_hw::restore_cfg(*ops, ctx, bus, dev, fn, *saved);
    }

    void syle_pci_pt_format_device_status(const syle_pci_pt_status_snapshot *snap,
                                          void (*log_text_fn)(const char *),
                                          void (*log_hex_fn)(uint64_t)) {
        if (snap)
            syle::pci_pt_hw::format_device_status(*snap, log_text_fn, log_hex_fn);
    }
}
