#include "hvdev.hpp"

namespace syle::pci_pt_hw {
    namespace {
        constexpr uint32_t nvme_offsets[hvdev::kNvmeObsCount] = {0, 4, 8, 0x14, 0x1c, 0x24, 0x28, 0x2c, 0x30, 0x34};

        void write_msix_entry(volatile uint32_t *slot, uint64_t addr, uint32_t data, bool masked) noexcept {
            slot[3] = 1u;  // Mask while updating vector entry.
            (void)slot[3]; // Flush posted MMIO mask write before changing address/data.
            slot[0] = static_cast<uint32_t>(addr & 0xffffffffu);
            slot[1] = static_cast<uint32_t>(addr >> 32);
            slot[2] = data;
#if defined(__x86_64__) || defined(__i386__)
            __asm__ volatile("mfence" ::: "memory");
#else
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
            slot[3] = masked ? 1u : 0u;
            (void)slot[3]; // Flush posted MMIO unmask/mask write.
        }
    }

    [[nodiscard]] uint8_t find_cap(const pci_cfg_ops &ops,
                                   uint8_t bus, uint8_t dev, uint8_t fn, uint8_t cap_id) noexcept {
        if (!ops.read32 || !(ops.read32(ops.ctx, bus, dev, fn, 4u) & 0x00100000u))
            return 0;
        auto ptr = static_cast<uint8_t>(ops.read32(ops.ctx, bus, dev, fn, 0x34u) & 0xfcu);
        for (unsigned n = 0; ptr >= 0x40u && n < 48u; ++n) {
            const uint32_t hdr = ops.read32(ops.ctx, bus, dev, fn, ptr);
            if ((hdr & 0xffu) == cap_id)
                return ptr;
            ptr = static_cast<uint8_t>((hdr >> 8) & 0xfcu);
        }
        return 0;
    }

    void wake_to_d0(const pci_cfg_ops &ops, uint8_t bus, uint8_t dev, uint8_t fn) noexcept {
        if (!ops.read32 || !ops.write16)
            return;
        const uint8_t pm = find_cap(ops, bus, dev, fn, 1u);
        if (!pm || pm > 0xf8u)
            return;
        const uint8_t offset = pm + 4u;
        const auto pmcsr = static_cast<uint16_t>(ops.read32(ops.ctx, bus, dev, fn, offset));
        if ((pmcsr & 3u) != 0u) {
            ops.write16(ops.ctx, bus, dev, fn, offset, static_cast<uint16_t>(pmcsr & ~3u));
            for (unsigned i = 0; i < 200000u; ++i)
                __asm__ volatile("pause" ::: "memory");
        }
    }

    [[nodiscard]] bool xhci_clean_reset(volatile uint8_t *base, uint32_t bar_size) noexcept {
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

    [[nodiscard]] bool validate_msix(uint16_t msix_ctrl, uint32_t table_reg, uint32_t pba_reg,
                       const uint64_t bar_sizes[6], const bool bar_has_va[6], unsigned max_msix,
                       unsigned irqs_remaining, hvdev::msix_layout &out) noexcept {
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

    void observe_mmio(hvdev::mmio_obs &obs, unsigned bar, uint64_t offset, unsigned width, bool write,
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
        for (unsigned i = 0; i < hvdev::kNvmeObsCount; ++i) {
            const uint32_t reg = nvme_offsets[i];
            // CC and queue configuration are writes; CAP/VS/CSTS are reads.
            if (reg < offset || reg - offset > width - 4u || write != (reg >= 0x14u && reg != 0x1cu))
                continue;
            obs.nvme_seen |= 1u << i;
            obs.nvme_values[i] = static_cast<uint32_t>(value >> ((reg - offset) * 8u));
        }
    }

    [[nodiscard]] const uint32_t *nvme_observed_offsets(unsigned *out_count) noexcept {
        if (out_count)
            *out_count = static_cast<unsigned>(hvdev::kNvmeObsCount);
        return nvme_offsets;
    }

    namespace {
        uint16_t read16(const pci_cfg_ops &ops,
                        uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) noexcept {
            const uint32_t v = ops.read32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(off & 0xfcu));
            return static_cast<uint16_t>(v >> ((off & 2u) * 8u));
        }
    }

    void mask_interrupts(const pci_cfg_ops &ops,
                         uint8_t bus, uint8_t dev, uint8_t fn,
                         uint8_t msi_cap, uint8_t msix_cap) noexcept {
        if (!ops.read32 || !ops.write16)
            return;
        if (msi_cap) {
            const uint8_t off = static_cast<uint8_t>(msi_cap + 2u);
            ops.write16(ops.ctx, bus, dev, fn, off, static_cast<uint16_t>(read16(ops, bus, dev, fn, off) & ~1u));
        }
        if (msix_cap) {
            const uint8_t off = static_cast<uint8_t>(msix_cap + 2u);
            const uint16_t ctl = read16(ops, bus, dev, fn, off);
            ops.write16(ops.ctx, bus, dev, fn, off, static_cast<uint16_t>((ctl | 0x4000u) & ~0x8000u));
        }
    }

    void prepare_msix(volatile uint32_t *table, unsigned phys_msix_count) noexcept {
        if (!table || !phys_msix_count)
            return;
        for (unsigned i = 0; i < phys_msix_count; ++i)
            table[4u * i + 3u] = 1u;
        (void)table[4u * (phys_msix_count - 1u) + 3u];
    }

    void sync_interrupts(const pci_cfg_ops &ops,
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
            ops.write16(ops.ctx, bus, dev, fn, off, static_cast<uint16_t>(read16(ops, bus, dev, fn, off) & ~1u));
        }
        if (msix_cap) {
            const uint8_t off = static_cast<uint8_t>(msix_cap + 2u);
            /* Mask without disabling: preserve hardware pending interrupts. */
            ops.write16(ops.ctx, bus, dev, fn, off, static_cast<uint16_t>(read16(ops, bus, dev, fn, off) | 0x4000u));
        }
        const uint32_t host_address = 0xfee00000u | (host_bsp_apic_id << 12u);
        if (msix_cap && table && phys_msix_count > 0u) {
            const unsigned programmed = irq_count < phys_msix_count ? irq_count : phys_msix_count;
            for (unsigned i = 0; i < programmed; ++i) {
                const bool masked = !(i < 64u && ((msix_unmasked_mask >> i) & 1u));
                write_msix_entry(table + 4u * i, host_address, host_vec_base + i, masked);
            }
            for (unsigned i = programmed; i < phys_msix_count; ++i)
                table[4u * i + 3u] = 1u;
            if (programmed < phys_msix_count)
                (void)table[4u * (phys_msix_count - 1u) + 3u];
            const uint16_t ctl = static_cast<uint16_t>((phys_msix_count - 1u) | (guest_msix_control & 0xc000u));
            ops.write16(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msix_cap + 2u), ctl);
        }
        if (msi_cap && msi_active) {
            ops.write32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 4u), host_address);
            if (msi_64bit)
                ops.write32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 8u), 0u);
            ops.write16(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + (msi_64bit ? 12u : 8u)),
                        static_cast<uint16_t>(host_vec_base));
            const uint16_t ctl = read16(ops, bus, dev, fn, static_cast<uint8_t>(msi_cap + 2u));
            if (ctl & 0x100u)
                ops.write32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + (msi_64bit ? 16u : 12u)), 0u);
            ops.write16(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 2u),
                        static_cast<uint16_t>((ctl & ~0x71u) | 1u));
        }
    }

    [[nodiscard]] bool quiesce_device(const pci_cfg_ops &ops,
                        uint8_t bus, uint8_t dev, uint8_t fn,
                        uint8_t msi_cap, uint8_t msix_cap,
                        unsigned max_polls) noexcept {
        if (!ops.read32 || !ops.write16)
            return false;
        mask_interrupts(ops, bus, dev, fn, msi_cap, msix_cap);
        ops.write16(ops.ctx, bus, dev, fn, 4u, 0x402u);
        if (read16(ops, bus, dev, fn, 4u) & 4u)
            return false;
        const uint8_t cap = find_cap(ops, bus, dev, fn, 0x10u);
        if (cap) {
            unsigned poll = 0;
            while (read16(ops, bus, dev, fn, static_cast<uint8_t>(cap + 10u)) & 0x20u) {
                if (++poll >= max_polls)
                    return false;
                __asm__ volatile("pause" ::: "memory");
            }
        }
        return true;
    }

    namespace {
        bool decode_probed_bar(uint32_t lo, uint32_t hi, uint32_t ml, uint32_t mh,
                               hvdev::probed_bar &b) noexcept {
            b = {};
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

    [[nodiscard]] bool probe_bars(const pci_cfg_ops &ops,
                    uint8_t bus, uint8_t dev, uint8_t fn,
                    hvdev::probed_bar (&out_bars)[6],
                    hvdev::overlap_fn existing_overlap, void *overlap_ctx) noexcept {
        if (!ops.read32 || !ops.write32)
            return false;
        hvdev::probed_bar tmp[6]{};
        unsigned present = 0;
        for (unsigned i = 0; i < 6u; ++i) {
            const uint8_t reg = static_cast<uint8_t>(0x10u + 4u * i);
            const uint32_t lo = ops.read32(ops.ctx, bus, dev, fn, reg);
            uint32_t hi = 0;
            const bool wide = !(lo & 1u) && (lo & 6u) == 4u;
            if (wide && i == 5u)
                return false;
            if (wide)
                hi = ops.read32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(reg + 4u));
            ops.write32(ops.ctx, bus, dev, fn, reg, UINT32_MAX);
            if (wide)
                ops.write32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(reg + 4u), UINT32_MAX);
            const uint32_t ml = ops.read32(ops.ctx, bus, dev, fn, reg);
            const uint32_t mh = wide ? ops.read32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(reg + 4u)) : 0u;
            ops.write32(ops.ctx, bus, dev, fn, reg, lo);
            if (wide)
                ops.write32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(reg + 4u), hi);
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

    void save_cfg(const pci_cfg_ops &ops,
                  uint8_t bus, uint8_t dev, uint8_t fn,
                  uint8_t msi_cap, uint8_t msix_cap,
                  hvdev::saved_cfg &out) noexcept {
        out = {};
        if (!ops.read32)
            return;
        out.msi_cap = msi_cap;
        out.msix_cap = msix_cap;
        out.command = read16(ops, bus, dev, fn, 4u);
        if (msi_cap) {
            out.msi_ctl = read16(ops, bus, dev, fn, static_cast<uint8_t>(msi_cap + 2u));
            const bool msi_64bit = (out.msi_ctl & 0x0080u) != 0u;
            out.msi_addr_lo = ops.read32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 4u));
            if (msi_64bit)
                out.msi_addr_hi = ops.read32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + 8u));
            out.msi_data = read16(ops, bus, dev, fn, static_cast<uint8_t>(msi_cap + (msi_64bit ? 12u : 8u)));
            if ((out.msi_ctl & 0x0100u) != 0u)
                out.msi_mask = ops.read32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(msi_cap + (msi_64bit ? 16u : 12u)));
        }
        out.msix_ctl = msix_cap ? read16(ops, bus, dev, fn, static_cast<uint8_t>(msix_cap + 2u)) : 0u;
        out.pm_cap = find_cap(ops, bus, dev, fn, 1u);
        out.pm_csr = out.pm_cap ? read16(ops, bus, dev, fn, static_cast<uint8_t>(out.pm_cap + 4u)) : 0u;
    }

    void restore_cfg(const pci_cfg_ops &ops,
                     uint8_t bus, uint8_t dev, uint8_t fn,
                     const hvdev::saved_cfg &saved) noexcept {
        if (!ops.write16)
            return;
        if (saved.msi_cap) {
            const bool msi_64bit = (saved.msi_ctl & 0x0080u) != 0u;
            /* Disable MSI while restoring address/data/mask so no half-programmed vector fires. */
            ops.write16(ops.ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + 2u),
                        static_cast<uint16_t>(saved.msi_ctl & ~1u));
            if (ops.write32) {
                ops.write32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + 4u), saved.msi_addr_lo);
                if (msi_64bit)
                    ops.write32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + 8u), saved.msi_addr_hi);
            }
            ops.write16(ops.ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + (msi_64bit ? 12u : 8u)),
                        saved.msi_data);
            if ((saved.msi_ctl & 0x0100u) != 0u && ops.write32)
                ops.write32(ops.ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + (msi_64bit ? 16u : 12u)),
                            saved.msi_mask);
            ops.write16(ops.ctx, bus, dev, fn, static_cast<uint8_t>(saved.msi_cap + 2u), saved.msi_ctl);
        }
        if (saved.msix_cap)
            ops.write16(ops.ctx, bus, dev, fn, static_cast<uint8_t>(saved.msix_cap + 2u), saved.msix_ctl);
        ops.write16(ops.ctx, bus, dev, fn, 4u, saved.command);
        /* PME status is W1C; preserve a pending event when restoring controls. */
        if (saved.pm_cap)
            ops.write16(ops.ctx, bus, dev, fn, static_cast<uint8_t>(saved.pm_cap + 4u),
                        static_cast<uint16_t>(saved.pm_csr & ~0x8000u));
    }

    void format_device_status(const hvdev::status_snapshot &snap,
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

namespace syle {

    namespace {

        constexpr uint8_t kPciCapIdMsi = 0x05u;
        constexpr uint8_t kPciCapIdMsix = 0x11u;

        bool same_iommu(const iommu_ops &a, const iommu_ops &b) noexcept {
            return a.ctx == b.ctx && a.map_dma == b.map_dma && a.unmap_dma == b.unmap_dma &&
                   a.flush_iotlb == b.flush_iotlb;
        }

    }  // namespace

    hv_status hvdev::attach(pci_bdf bdf, const pci_cfg_ops &cfg) noexcept {
        if (_dma_count > 0)
            return hv_status::busy;
        if (bdf.dev >= 32u || bdf.fn >= 8u || !cfg.read32 || !cfg.write32 || !cfg.write16)
            return hv_status::invalid_arg;
        if (bdf.segment != 0u)
            return hv_status::unsupported;

        _bdf = bdf;
        _cfg = cfg;
        _msi_cap = pci_pt_hw::find_cap(cfg, bdf.bus, bdf.dev, bdf.fn, kPciCapIdMsi);
        _msix_cap = pci_pt_hw::find_cap(cfg, bdf.bus, bdf.dev, bdf.fn, kPciCapIdMsix);
        _msix_table_size = 0;
        if (_msix_cap != 0) {
            const uint32_t msix_hdr = cfg.read32(cfg.ctx, bdf.bus, bdf.dev, bdf.fn, _msix_cap);
            const uint16_t msix_ctrl = static_cast<uint16_t>(msix_hdr >> 16);
            _msix_table_size = static_cast<uint16_t>((msix_ctrl & 0x7ffu) + 1u);
        }
        _attached = true;
        _probed = false;
        return hv_status::ok;
    }

    hv_status hvdev::attach(pci_bdf bdf, const pci_cfg_ops &cfg, uint8_t msi_cap, uint8_t msix_cap) noexcept {
        if (_dma_count > 0)
            return hv_status::busy;
        if (bdf.dev >= 32u || bdf.fn >= 8u || !cfg.read32 || !cfg.write32 || !cfg.write16)
            return hv_status::invalid_arg;
        if (bdf.segment != 0u)
            return hv_status::unsupported;
        _bdf = bdf;
        _cfg = cfg;
        _msi_cap = msi_cap;
        _msix_cap = msix_cap;
        _msix_table_size = 0;
        if (_msix_cap != 0) {
            const uint32_t msix_hdr = cfg.read32(cfg.ctx, bdf.bus, bdf.dev, bdf.fn, _msix_cap);
            const uint16_t msix_ctrl = static_cast<uint16_t>(msix_hdr >> 16);
            _msix_table_size = static_cast<uint16_t>((msix_ctrl & 0x7ffu) + 1u);
        }
        _attached = true;
        _probed = false;
        return hv_status::ok;
    }

    hv_status hvdev::probe(pci_bdf bdf, const pci_cfg_ops &cfg) noexcept {
        if (_dma_count > 0)
            return hv_status::busy;
        if (bdf.dev >= 32u || bdf.fn >= 8u || !cfg.read32 || !cfg.write32 || !cfg.write16)
            return hv_status::invalid_arg;
        if (bdf.segment != 0u)
            return hv_status::unsupported;

        const uint32_t vendor_dev = cfg.read32(cfg.ctx, bdf.bus, bdf.dev, bdf.fn, 0x00u);
        if (vendor_dev == 0xffffffffu || (vendor_dev & 0xffffu) == 0xffffu)
            return hv_status::unsupported;

        probed_bar probed_bars[6]{};
        if (!pci_pt_hw::probe_bars(cfg, bdf.bus, bdf.dev, bdf.fn, probed_bars, nullptr, nullptr))
            return hv_status::hw_fault;

        _bdf = bdf;
        _cfg = cfg;
        _msi_cap = pci_pt_hw::find_cap(cfg, bdf.bus, bdf.dev, bdf.fn, kPciCapIdMsi);
        _msix_cap = pci_pt_hw::find_cap(cfg, bdf.bus, bdf.dev, bdf.fn, kPciCapIdMsix);
        _msix_table_size = 0;
        if (_msix_cap != 0) {
            const uint32_t msix_hdr = cfg.read32(cfg.ctx, bdf.bus, bdf.dev, bdf.fn, _msix_cap);
            const uint16_t msix_ctrl = static_cast<uint16_t>(msix_hdr >> 16);
            _msix_table_size = static_cast<uint16_t>((msix_ctrl & 0x7ffu) + 1u);
        }
        for (uint8_t i = 0; i < 6; ++i) {
            _bars[i].hpa = probed_bars[i].host;
            _bars[i].size = probed_bars[i].size;
            _bars[i].is_mmio = !probed_bars[i].io && probed_bars[i].size != 0;
            _bars[i].is_64bit = probed_bars[i].wide;
            _bars[i].prefetchable = (probed_bars[i].flags & 0x8u) != 0;
        }
        _attached = true;
        _probed = true;
        return hv_status::ok;
    }

    hv_status hvdev::probe_bars(probed_bar (&out_bars)[6], overlap_fn existing_overlap, void *overlap_ctx) noexcept {
        if (!_attached)
            return hv_status::invalid_state;
        probed_bar raw[6]{};
        if (!pci_pt_hw::probe_bars(_cfg, _bdf.bus, _bdf.dev, _bdf.fn, raw, existing_overlap, overlap_ctx))
            return hv_status::hw_fault;
        for (uint8_t i = 0; i < 6; ++i) {
            out_bars[i] = raw[i];
            _bars[i].hpa = raw[i].host;
            _bars[i].size = raw[i].size;
            _bars[i].is_mmio = !raw[i].io && raw[i].size != 0;
            _bars[i].is_64bit = raw[i].wide;
            _bars[i].prefetchable = (raw[i].flags & 0x8u) != 0;
        }
        _probed = true;
        return hv_status::ok;
    }

    uint8_t hvdev::find_cap(uint8_t cap_id) const noexcept {
        if (!_attached)
            return 0;
        return pci_pt_hw::find_cap(_cfg, _bdf.bus, _bdf.dev, _bdf.fn, cap_id);
    }

    void hvdev::save_cfg(saved_cfg &out) const noexcept {
        out = {};
        if (!_attached)
            return;
        pci_pt_hw::save_cfg(_cfg, _bdf.bus, _bdf.dev, _bdf.fn, _msi_cap, _msix_cap, out);
    }

    void hvdev::restore_cfg(const saved_cfg &saved) const noexcept {
        if (!_attached)
            return;
        pci_pt_hw::restore_cfg(_cfg, _bdf.bus, _bdf.dev, _bdf.fn, saved);
    }

    void hvdev::wake_to_d0() const noexcept {
        if (!_attached)
            return;
        pci_pt_hw::wake_to_d0(_cfg, _bdf.bus, _bdf.dev, _bdf.fn);
    }

    void hvdev::mask_interrupts() const noexcept {
        if (!_attached)
            return;
        pci_pt_hw::mask_interrupts(_cfg, _bdf.bus, _bdf.dev, _bdf.fn, _msi_cap, _msix_cap);
    }

    void hvdev::sync_interrupts(bool msi_64bit, unsigned phys_msix_count, volatile uint32_t *table,
                                uint32_t host_bsp_apic_id, uint32_t host_vec_base, unsigned irq_count,
                                uint64_t msix_unmasked_mask, uint16_t guest_msix_control,
                                bool msi_active) const noexcept {
        if (!_attached)
            return;
        pci_pt_hw::sync_interrupts(_cfg, _bdf.bus, _bdf.dev, _bdf.fn, _msi_cap, msi_64bit, _msix_cap,
                                   phys_msix_count, table, host_bsp_apic_id, host_vec_base, irq_count,
                                   msix_unmasked_mask, guest_msix_control, msi_active);
    }

    hv_status hvdev::quiesce(unsigned max_polls) noexcept {
        if (!_attached)
            return hv_status::invalid_state;
        if (!pci_pt_hw::quiesce_device(_cfg, _bdf.bus, _bdf.dev, _bdf.fn, _msi_cap, _msix_cap, max_polls))
            return hv_status::hw_fault;
        return hv_status::ok;
    }

    hv_status hvdev::quiesce_and_reset(unsigned max_polls) noexcept {
        if (!_probed)
            return hv_status::invalid_state;
        pci_pt_hw::wake_to_d0(_cfg, _bdf.bus, _bdf.dev, _bdf.fn);
        if (!pci_pt_hw::quiesce_device(_cfg, _bdf.bus, _bdf.dev, _bdf.fn, _msi_cap, _msix_cap, max_polls))
            return hv_status::hw_fault;
        return hv_status::ok;
    }

    hv_status hvdev::bind_iommu(const iommu_ops &iommu, uint64_t gpa, uint64_t hpa, uint64_t size,
                                unsigned perms) noexcept {
        if (!_probed || _quarantined_dma_count > 0)
            return hv_status::invalid_state;
        if (!iommu.map_dma || !iommu.unmap_dma || !iommu.flush_iotlb || size == 0 || (gpa & 0xfffu) || (hpa & 0xfffu) ||
            (size & 0xfffu) || gpa + size < gpa || hpa + size < hpa)
            return hv_status::invalid_arg;
        if (_dma_count > 0 && !same_iommu(_iommu, iommu))
            return hv_status::invalid_state;

        size_t free_idx = kMaxDmaMappings;
        for (size_t i = 0; i < kMaxDmaMappings; ++i) {
            const auto &m = _dma_mappings[i];
            if (!m.active) {
                if (free_idx == kMaxDmaMappings)
                    free_idx = i;
                continue;
            }
            if (gpa < m.gpa + m.size && m.gpa < gpa + size)
                return hv_status::busy;
        }
        if (free_idx == kMaxDmaMappings)
            return hv_status::no_memory;

        const uint16_t packed = _bdf.packed();
        if (!iommu.map_dma(iommu.ctx, packed, gpa, hpa, size, perms))
            return hv_status::hw_fault;
        if (!iommu.flush_iotlb(iommu.ctx, packed)) {
            // Only release ownership if rollback unmap + IOTLB flush both succeed;
            // otherwise retain the mapping slot for explicit unbind_iommu() retry.
            const bool rolled_unmap = iommu.unmap_dma(iommu.ctx, packed, gpa, size);
            const bool rolled_flush = rolled_unmap && iommu.flush_iotlb(iommu.ctx, packed);
            if (!rolled_flush) {
                _dma_mappings[free_idx] = {gpa, hpa, size, true, rolled_unmap, true};
                ++_dma_count;
                ++_quarantined_dma_count;
                _iommu = iommu;
            }
            return hv_status::hw_fault;
        }
        _dma_mappings[free_idx] = {gpa, hpa, size, true, false, false};
        ++_dma_count;
        _iommu = iommu;
        return hv_status::ok;
    }

    hv_status hvdev::unbind_iommu(uint64_t gpa, uint64_t size) noexcept {
        if (!_probed || _dma_count == 0 || !_iommu.unmap_dma || !_iommu.flush_iotlb)
            return hv_status::invalid_state;
        if (size == 0 || (gpa & 0xfffu) || (size & 0xfffu) || gpa + size < gpa)
            return hv_status::invalid_arg;

        size_t match_idx = kMaxDmaMappings;
        for (size_t i = 0; i < kMaxDmaMappings; ++i) {
            const auto &m = _dma_mappings[i];
            if (m.active && m.gpa == gpa && m.size == size) {
                match_idx = i;
                break;
            }
        }
        if (match_idx == kMaxDmaMappings)
            return hv_status::invalid_arg;

        auto &m = _dma_mappings[match_idx];
        const uint16_t packed = _bdf.packed();
        if (!m.unmapped) {
            if (!_iommu.unmap_dma(_iommu.ctx, packed, gpa, size)) {
                if (!m.quarantined) {
                    m.quarantined = true;
                    ++_quarantined_dma_count;
                }
                return hv_status::hw_fault;
            }
            m.unmapped = true;
        }
        if (!_iommu.flush_iotlb(_iommu.ctx, packed)) {
            if (!m.quarantined) {
                m.quarantined = true;
                ++_quarantined_dma_count;
            }
            return hv_status::hw_fault;
        }
        if (m.quarantined)
            --_quarantined_dma_count;
        m = {};
        --_dma_count;
        if (_dma_count == 0)
            _iommu = {};
        return hv_status::ok;
    }

    hv_status hvdev::read_bar(uint8_t index, pci_bar_info &out) const noexcept {
        if (!_probed || index >= 6)
            return hv_status::invalid_arg;
        out = _bars[index];
        return hv_status::ok;
    }

    hv_status hvdev::configure_msix(volatile uint32_t *table, uint16_t entry, uint64_t addr, uint32_t data,
                                    bool masked) noexcept {
        if (!_probed || !table)
            return hv_status::invalid_arg;
        if (_quarantined_dma_count > 0)
            return hv_status::invalid_state;
        if (_msix_cap == 0 || _msix_table_size == 0)
            return hv_status::unsupported;
        if (entry >= _msix_table_size)
            return hv_status::invalid_arg;
        pci_pt_hw::write_msix_entry(table + static_cast<size_t>(entry) * 4u, addr, data, masked);
        return hv_status::ok;
    }

    bool hvdev::validate_msix(uint16_t msix_ctrl, uint32_t table_reg, uint32_t pba_reg, const uint64_t bar_sizes[6],
                              const bool bar_has_va[6], unsigned max_msix, unsigned irqs_remaining,
                              msix_layout &out) noexcept {
        return pci_pt_hw::validate_msix(msix_ctrl, table_reg, pba_reg, bar_sizes, bar_has_va, max_msix,
                                        irqs_remaining, out);
    }

    void hvdev::prepare_msix(volatile uint32_t *table, unsigned phys_msix_count) noexcept {
        pci_pt_hw::prepare_msix(table, phys_msix_count);
    }

    bool hvdev::xhci_clean_reset(volatile uint8_t *base, uint32_t bar_size) noexcept {
        return pci_pt_hw::xhci_clean_reset(base, bar_size);
    }

    void hvdev::observe_mmio(mmio_obs &obs, unsigned bar, uint64_t offset, unsigned width, bool write,
                             uint64_t value) noexcept {
        pci_pt_hw::observe_mmio(obs, bar, offset, width, write, value);
    }

    void hvdev::format_device_status(const status_snapshot &snap, void (*log_text_fn)(const char *),
                                     void (*log_hex_fn)(uint64_t)) noexcept {
        pci_pt_hw::format_device_status(snap, log_text_fn, log_hex_fn);
    }

}  // namespace syle
