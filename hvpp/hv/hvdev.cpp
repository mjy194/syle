#include "hvdev.hpp"

#include "native/pci_pt_hw.h"

namespace syle {

    namespace {

        constexpr uint8_t kPciCapIdMsi = 0x05u;
        constexpr uint8_t kPciCapIdMsix = 0x11u;

        syle_pci_pt_cfg_ops to_pt_cfg_ops(const pci_cfg_ops &cfg) noexcept {
            syle_pci_pt_cfg_ops out{};
            out.read32 = cfg.read32;
            out.write32 = cfg.write32;
            out.write16 = cfg.write16;
            return out;
        }

        bool same_iommu(const iommu_ops &a, const iommu_ops &b) noexcept {
            return a.ctx == b.ctx && a.map_dma == b.map_dma && a.unmap_dma == b.unmap_dma &&
                   a.flush_iotlb == b.flush_iotlb;
        }

        syle_pci_pt_mmio_obs to_hw_obs(const hvdev::mmio_obs &in) noexcept {
            syle_pci_pt_mmio_obs out{};
            out.is_nvme = in.is_nvme;
            out.mmio_reads = in.mmio_reads;
            out.mmio_writes = in.mmio_writes;
            out.last_offset = in.last_offset;
            out.last_value = in.last_value;
            out.last_bar = in.last_bar;
            out.last_width = in.last_width;
            out.last_write = in.last_write;
            out.nvme_seen = in.nvme_seen;
            for (size_t i = 0; i < hvdev::kNvmeObsCount; ++i)
                out.nvme_values[i] = in.nvme_values[i];
            return out;
        }

        void from_hw_obs(const syle_pci_pt_mmio_obs &in, hvdev::mmio_obs &out) noexcept {
            out.is_nvme = in.is_nvme;
            out.mmio_reads = in.mmio_reads;
            out.mmio_writes = in.mmio_writes;
            out.last_offset = in.last_offset;
            out.last_value = in.last_value;
            out.last_bar = in.last_bar;
            out.last_width = in.last_width;
            out.last_write = in.last_write;
            out.nvme_seen = in.nvme_seen;
            for (size_t i = 0; i < hvdev::kNvmeObsCount; ++i)
                out.nvme_values[i] = in.nvme_values[i];
        }

    }  // namespace

    hv_status hvdev::attach(pci_bdf bdf, const pci_cfg_ops &cfg) noexcept {
        if (_dma_count > 0)
            return hv_status::busy;
        if (bdf.dev >= 32u || bdf.fn >= 8u || !cfg.read32 || !cfg.write32 || !cfg.write16)
            return hv_status::invalid_arg;

        const auto pt_ops = to_pt_cfg_ops(cfg);
        _bdf = bdf;
        _cfg = cfg;
        _msi_cap = pci_pt_hw::find_cap(pt_ops, cfg.ctx, bdf.bus, bdf.dev, bdf.fn, kPciCapIdMsi);
        _msix_cap = pci_pt_hw::find_cap(pt_ops, cfg.ctx, bdf.bus, bdf.dev, bdf.fn, kPciCapIdMsix);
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

        const uint32_t vendor_dev = cfg.read32(cfg.ctx, bdf.bus, bdf.dev, bdf.fn, 0x00u);
        if (vendor_dev == 0xffffffffu || (vendor_dev & 0xffffu) == 0xffffu)
            return hv_status::unsupported;

        const auto pt_ops = to_pt_cfg_ops(cfg);
        syle_pci_pt_probed_bar probed_bars[6]{};
        if (!pci_pt_hw::probe_bars(pt_ops, cfg.ctx, bdf.bus, bdf.dev, bdf.fn, probed_bars, nullptr, nullptr))
            return hv_status::hw_fault;

        _bdf = bdf;
        _cfg = cfg;
        _msi_cap = pci_pt_hw::find_cap(pt_ops, cfg.ctx, bdf.bus, bdf.dev, bdf.fn, kPciCapIdMsi);
        _msix_cap = pci_pt_hw::find_cap(pt_ops, cfg.ctx, bdf.bus, bdf.dev, bdf.fn, kPciCapIdMsix);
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
        const auto pt_ops = to_pt_cfg_ops(_cfg);
        syle_pci_pt_probed_bar raw[6]{};
        if (!pci_pt_hw::probe_bars(pt_ops, _cfg.ctx, _bdf.bus, _bdf.dev, _bdf.fn, raw, existing_overlap, overlap_ctx))
            return hv_status::hw_fault;
        for (uint8_t i = 0; i < 6; ++i) {
            out_bars[i] = {raw[i].host, raw[i].size, raw[i].flags, raw[i].io, raw[i].wide, raw[i].high};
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
        const auto pt_ops = to_pt_cfg_ops(_cfg);
        return pci_pt_hw::find_cap(pt_ops, _cfg.ctx, _bdf.bus, _bdf.dev, _bdf.fn, cap_id);
    }

    void hvdev::save_cfg(saved_cfg &out) const noexcept {
        out = {};
        if (!_attached)
            return;
        const auto pt_ops = to_pt_cfg_ops(_cfg);
        syle_pci_pt_saved_cfg raw{};
        pci_pt_hw::save_cfg(pt_ops, _cfg.ctx, _bdf.bus, _bdf.dev, _bdf.fn, _msi_cap, _msix_cap, raw);
        out = {raw.command, raw.msi_ctl, raw.msix_ctl, raw.pm_csr,
               raw.msi_addr_lo, raw.msi_addr_hi, raw.msi_data, raw.msi_mask,
               raw.msi_cap, raw.msix_cap, raw.pm_cap};
    }

    void hvdev::restore_cfg(const saved_cfg &saved) const noexcept {
        if (!_attached)
            return;
        const auto pt_ops = to_pt_cfg_ops(_cfg);
        const syle_pci_pt_saved_cfg raw{saved.command, saved.msi_ctl, saved.msix_ctl, saved.pm_csr,
                                        saved.msi_addr_lo, saved.msi_addr_hi, saved.msi_data, saved.msi_mask,
                                        saved.msi_cap, saved.msix_cap, saved.pm_cap};
        pci_pt_hw::restore_cfg(pt_ops, _cfg.ctx, _bdf.bus, _bdf.dev, _bdf.fn, raw);
    }

    void hvdev::wake_to_d0() const noexcept {
        if (!_attached)
            return;
        const auto pt_ops = to_pt_cfg_ops(_cfg);
        pci_pt_hw::wake_to_d0(pt_ops, _cfg.ctx, _bdf.bus, _bdf.dev, _bdf.fn);
    }

    void hvdev::mask_interrupts() const noexcept {
        if (!_attached)
            return;
        const auto pt_ops = to_pt_cfg_ops(_cfg);
        pci_pt_hw::mask_interrupts(pt_ops, _cfg.ctx, _bdf.bus, _bdf.dev, _bdf.fn, _msi_cap, _msix_cap);
    }

    void hvdev::sync_interrupts(bool msi_64bit, unsigned phys_msix_count, volatile uint32_t *table,
                                uint32_t host_bsp_apic_id, uint32_t host_vec_base, unsigned irq_count,
                                uint64_t msix_unmasked_mask, uint16_t guest_msix_control,
                                bool msi_active) const noexcept {
        if (!_attached)
            return;
        const auto pt_ops = to_pt_cfg_ops(_cfg);
        pci_pt_hw::sync_interrupts(pt_ops, _cfg.ctx, _bdf.bus, _bdf.dev, _bdf.fn, _msi_cap, msi_64bit, _msix_cap,
                                   phys_msix_count, table, host_bsp_apic_id, host_vec_base, irq_count,
                                   msix_unmasked_mask, guest_msix_control, msi_active);
    }

    hv_status hvdev::quiesce(unsigned max_polls) noexcept {
        if (!_attached)
            return hv_status::invalid_state;
        const auto pt_ops = to_pt_cfg_ops(_cfg);
        if (!pci_pt_hw::quiesce_device(pt_ops, _cfg.ctx, _bdf.bus, _bdf.dev, _bdf.fn, _msi_cap, _msix_cap, max_polls))
            return hv_status::hw_fault;
        return hv_status::ok;
    }

    hv_status hvdev::quiesce_and_reset(unsigned max_polls) noexcept {
        if (!_probed)
            return hv_status::invalid_state;
        const auto pt_ops = to_pt_cfg_ops(_cfg);
        pci_pt_hw::wake_to_d0(pt_ops, _cfg.ctx, _bdf.bus, _bdf.dev, _bdf.fn);
        if (!pci_pt_hw::quiesce_device(pt_ops, _cfg.ctx, _bdf.bus, _bdf.dev, _bdf.fn, _msi_cap, _msix_cap, max_polls))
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
        volatile uint32_t *slot = table + static_cast<size_t>(entry) * 4u;
        slot[3] = 1u;  // Mask while updating vector entry.
        slot[0] = static_cast<uint32_t>(addr & 0xffffffffu);
        slot[1] = static_cast<uint32_t>(addr >> 32);
        slot[2] = data;
        slot[3] = masked ? 1u : 0u;
        return hv_status::ok;
    }

    bool hvdev::validate_msix(uint16_t msix_ctrl, uint32_t table_reg, uint32_t pba_reg, const uint64_t bar_sizes[6],
                              const bool bar_has_va[6], unsigned max_msix, unsigned irqs_remaining,
                              msix_layout &out) noexcept {
        syle_pci_pt_msix_layout raw{};
        if (!pci_pt_hw::validate_msix(msix_ctrl, table_reg, pba_reg, bar_sizes, bar_has_va, max_msix, irqs_remaining,
                                      raw))
            return false;
        out = {raw.table_reg, raw.pba_reg, raw.phys_count, raw.irq_count};
        return true;
    }

    void hvdev::prepare_msix(volatile uint32_t *table, unsigned phys_msix_count) noexcept {
        pci_pt_hw::prepare_msix(table, phys_msix_count);
    }

    bool hvdev::xhci_clean_reset(volatile uint8_t *base, uint32_t bar_size) noexcept {
        return pci_pt_hw::xhci_clean_reset(base, bar_size);
    }

    void hvdev::observe_mmio(mmio_obs &obs, unsigned bar, uint64_t offset, unsigned width, bool write,
                             uint64_t value) noexcept {
        auto raw = to_hw_obs(obs);
        pci_pt_hw::observe_mmio(raw, bar, offset, width, write, value);
        from_hw_obs(raw, obs);
    }

    void hvdev::format_device_status(const status_snapshot &snap, void (*log_text_fn)(const char *),
                                     void (*log_hex_fn)(uint64_t)) noexcept {
        syle_pci_pt_mmio_obs raw_obs{};
        if (snap.obs)
            raw_obs = to_hw_obs(*snap.obs);
        const syle_pci_pt_status_snapshot raw{
            snap.slot,
            snap.bdf,
            snap.irq_count,
            snap.guest_cmd,
            snap.host_command,
            snap.guest_msi_en,
            snap.guest_msix_control,
            snap.msix_valid_unmasked,
            snap.host_received,
            snap.pending,
            snap.delivered_irqs,
            snap.native_bar_mask,
            snap.obs ? &raw_obs : nullptr,
        };
        pci_pt_hw::format_device_status(raw, log_text_fn, log_hex_fn);
    }

}  // namespace syle
