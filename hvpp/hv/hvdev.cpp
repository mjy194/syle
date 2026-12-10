#include "hvdev.hpp"

#include "host/pci_pt_hw.h"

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

    }  // namespace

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
        _probed = true;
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

}  // namespace syle
