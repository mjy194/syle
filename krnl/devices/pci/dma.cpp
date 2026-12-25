#include "dma.hpp"

namespace krnl::pci {
    using syle::hv_status;

    bool dma_mappings::quarantined() const noexcept {
        for (size_t i = 0; i < _count; ++i)
            if (_ranges[i].phase != state::mapped)
                return true;
        return _busy;
    }

    size_t dma_mappings::mapped_count() const noexcept {
        size_t n = 0;
        for (size_t i = 0; i < _count; ++i)
            n += _ranges[i].phase != state::flush_pending;
        return n;
    }

    hv_status dma_mappings::bind(const syle::iommu_ops &ops, uint64_t gpa, uint64_t hpa,
                                 uint64_t size, unsigned perms) noexcept {
        if (!_open || quarantined())
            return hv_status::invalid_state;
        if (!ops.valid() || !size || !perms || (perms & ~3u) || ((gpa | hpa | size) & 4095u) ||
            size > UINT64_MAX - gpa || size > UINT64_MAX - hpa)
            return hv_status::invalid_arg;
        if (_count && (_ops.ctx != ops.ctx || _ops.map_dma != ops.map_dma || _ops.unmap_dma != ops.unmap_dma ||
                       _ops.flush_iotlb != ops.flush_iotlb))
            return hv_status::invalid_state;
        for (size_t i = 0; i < _count; ++i) {
            const auto &m = _ranges[i];
            if (gpa < m.gpa + m.size && m.gpa < gpa + size)
                return hv_status::busy;
        }
        if (_count == capacity)
            return hv_status::no_memory;
        _busy = true;
        if (!ops.map_dma(ops.ctx, _bdf, gpa, hpa, size, perms)) {
            _busy = false;
            return hv_status::hw_fault;
        }
        _ops = ops;
        _ranges[_count++] = {gpa, hpa, size, state::mapped};
        const bool published = _ops.flush_iotlb(_ops.ctx, _bdf);
        if (!published)
            (void)revoke(_count - 1); // Any unfinished rollback remains quarantined.
        _busy = false;
        return published ? hv_status::ok : hv_status::hw_fault;
    }

    bool dma_mappings::revoke(size_t index) noexcept {
        auto &m = _ranges[index];
        if (m.phase != state::flush_pending) {
            m.phase = state::unmap_pending;
            if (!_ops.unmap_dma(_ops.ctx, _bdf, m.gpa, m.size))
                return false;
            m.phase = state::flush_pending;
        }
        if (!_ops.flush_iotlb(_ops.ctx, _bdf))
            return false;
        // Preserve acquisition order even when revocations complete out of order.
        for (size_t i = index + 1; i < _count; ++i)
            _ranges[i - 1] = _ranges[i];
        _ranges[--_count] = {};
        if (!_count)
            _ops = {};
        return true;
    }

    hv_status dma_mappings::unbind(uint64_t gpa, uint64_t size) noexcept {
        if (_busy || !bound())
            return hv_status::invalid_state;
        for (size_t i = 0; i < _count; ++i) {
            if (_ranges[i].gpa != gpa || _ranges[i].size != size)
                continue;
            _busy = true;
            const bool ok = revoke(i);
            _busy = false;
            return ok ? hv_status::ok : hv_status::hw_fault;
        }
        return hv_status::invalid_arg;
    }

    bool dma_mappings::drain() noexcept {
        if (_busy)
            return false;
        _busy = true;
        for (size_t i = _count; i; --i)
            (void)revoke(i - 1);
        _busy = false;
        return !bound();
    }
}  // namespace krnl::pci
