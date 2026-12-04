#include "passthrough.hpp"

namespace syle {

    bool passthrough_device::attach(uint16_t bdf, uint32_t host_irq, const passthrough_hw_ops &hw,
                                    const iommu_ops *iommu) noexcept {
        if (_attached || _failed || !hw.bind_irq || !hw.unbind_irq)
            return false;
        if (iommu && (!iommu->map_dma || !iommu->unmap_dma || !iommu->flush_iotlb))
            return false;
        if (!hw.bind_irq(hw.ctx, bdf, host_irq)) {
            _failed = true;
            return false;
        }
        _bdf = bdf;
        _host_irq = host_irq;
        _hw = hw;
        if (iommu) {
            _iommu = *iommu;
            _has_iommu = true;
        } else {
            _iommu = {};
            _has_iommu = false;
        }
        _attached = true;
        return true;
    }

    bool passthrough_device::detach() noexcept {
        if (!_attached)
            return !_failed;
        if (_has_iommu && !_iommu.flush_iotlb(_iommu.ctx, _bdf)) {
            _failed = true;
            return false;
        }
        if (!_hw.unbind_irq(_hw.ctx, _bdf, _host_irq)) {
            _failed = true;
            return false;
        }
        _attached = false;
        _failed = false;
        _bdf = 0;
        _host_irq = 0;
        _hw = {};
        _iommu = {};
        _has_iommu = false;
        return true;
    }

    bool passthrough_device::service_irq() noexcept {
        if (!_attached || _failed || !_hw.service_irq)
            return false;
        if (!_hw.service_irq(_hw.ctx, _bdf, _host_irq)) {
            _failed = true;
            return false;
        }
        return true;
    }

    bool passthrough_device::map_dma(uint64_t gpa, uint64_t hpa, uint64_t size, unsigned perms) noexcept {
        if (!_attached || _failed || !size)
            return false;
        if (!_has_iommu)
            return true;
        if (!_iommu.map_dma(_iommu.ctx, _bdf, gpa, hpa, size, perms) || !_iommu.flush_iotlb(_iommu.ctx, _bdf)) {
            _failed = true;
            return false;
        }
        return true;
    }

    bool passthrough_device::unmap_dma(uint64_t gpa, uint64_t size) noexcept {
        if (!_attached || _failed || !size)
            return false;
        if (!_has_iommu)
            return true;
        if (!_iommu.unmap_dma(_iommu.ctx, _bdf, gpa, size) || !_iommu.flush_iotlb(_iommu.ctx, _bdf)) {
            _failed = true;
            return false;
        }
        return true;
    }

}  // namespace syle
