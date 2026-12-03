#include "hvmem.hpp"

extern "C" {
    #include "../../hv/firmware_memory.h"
}

namespace {
    class operation_guard final {
        public:
            explicit operation_guard(bool &busy) noexcept : _busy(busy), _entered(!busy) {
                if (_entered)
                    _busy = true;
            }

            ~operation_guard() noexcept {
                if (_entered)
                    _busy = false;
            }

            operation_guard(const operation_guard &) = delete;
            operation_guard &operator=(const operation_guard &) = delete;

            explicit operator bool() const noexcept {
                return _entered;
            }

        private:
            bool &_busy;
            bool _entered;
    };

    bool record_empty(const firmware_memory &memory) noexcept {
        if (memory.address_space.context || memory.address_space.map_bar || memory.address_space.unmap_bar ||
            memory.address_space.update_types)
            return false;
        if (memory.paging_policy || memory.startup_paging_policy || memory.prepared || memory.quarantined ||
            memory.eptp || memory.rejected_token || memory.mmio_pd_page || memory.mmio_pt_count || memory.flash_pages ||
            memory.physical_bits || memory.owner.context || memory.owner.allocate || memory.owner.release ||
            memory.owner.map || memory.owner.writeback)
            return false;
        for (unsigned i = 0; i < FWM_RAM_PAGES; ++i)
            if (memory.ram[i])
                return false;
        for (unsigned i = 0; i < FWM_FLASH_PAGES; ++i)
            if (memory.flash[i])
                return false;
        for (unsigned i = 0; i < FWM_TABLE_PAGES; ++i)
            if (memory.tables[i])
                return false;
        for (unsigned i = 0; i < FWM_HASH_SLOTS; ++i)
            if (memory.owned_hash[i])
                return false;
        for (unsigned i = 0; i < FWM_MMIO_HIGH_PDS; ++i)
            if (memory.mmio_high_pd_pages[i])
                return false;
        for (unsigned i = 0; i < FWM_MAX_MMIO_BARS; ++i)
            if (memory.mmio_pt_pages[i] || memory.mmio_bars[i].size)
                return false;
        return true;
    }
}  // namespace

namespace syle {
    mem_coord::mem_coord(const fwm_cpp_lifecycle_ops &ops) noexcept : _ops(ops) {}

    mem_coord::~mem_coord() noexcept {
        if (_published)
            __builtin_trap();
    }

    bool mem_coord::bind_provider(const void *provider) noexcept {
        if (!provider || (_provider && _provider != provider))
            return false;
        _provider = provider;
        return true;
    }

    bool mem_coord::matches(const fwm_cpp_lifecycle_ops &ops) const noexcept {
        return _ops.context == ops.context && _ops.can_release == ops.can_release &&
               _ops.can_retain == ops.can_retain && _ops.quiescent == ops.quiescent &&
               _ops.invalidate == ops.invalidate;
    }

    bool mem_coord::can_release(const firmware_memory &record) const noexcept {
        return _provider && (!_published || _ops.can_release(_ops.context, &record));
    }

    bool mem_coord::can_retain(const firmware_memory &record) const noexcept {
        return _provider && _ops.can_retain(_ops.context, &record);
    }

    void mem_coord::publish() noexcept {
        _published = true;
    }

    void mem_coord::released() noexcept {
        _published = false;
    }

    hvmem::hvmem(firmware_memory &record, mem_coord &coord) noexcept : _record(record), _coord(coord) {}

    hvmem::~hvmem() noexcept {
        if (!closed())
            __builtin_trap();
    }

    bool hvmem::accepts(const firmware_memory &record) noexcept {
        return record_empty(record);
    }

    bool hvmem::closed() const noexcept {
        return !_busy && (_phase == fwm_cpp_empty || _phase == fwm_cpp_closed) && record_empty(_record);
    }

    bool hvmem::owns(const firmware_memory *record) const noexcept {
        return &_record == record;
    }

    bool hvmem::can_reset(bool retained) const noexcept {
        return !_busy && (retained ? _phase == fwm_cpp_retained : closed());
    }

    bool hvmem::open(const sg_memory_ops &ops, const void *code, size_t code_size, const void *vars, size_t vars_size,
                     unsigned bits) noexcept {
        if (!closed() || !_coord.provider() || _generation == UINT64_MAX)
            return false;
        operation_guard operation(_busy);
        if (!operation)
            return false;
        _phase = fwm_cpp_opening;
        ++_generation;
        if (!fwm_prepare_backing(&_record, &ops, code, code_size, vars, vars_size, bits)) {
            // fwm_prepare may have freed only a prefix during its own unwind.
            // Keep the exact original bank and allocator callbacks until close.
            _phase = _record.quarantined ? fwm_cpp_quarantined : fwm_cpp_failed;
            return false;
        }
        _phase = fwm_cpp_ready;
        return true;
    }

    bool hvmem::publish() noexcept {
        operation_guard operation(_busy);
        if (!operation)
            return false;
        if (_phase != fwm_cpp_ready && _phase != fwm_cpp_published)
            return false;
        if (!_record.prepared || _record.quarantined)
            return false;
        _coord.publish();
        _phase = fwm_cpp_published;
        return true;
    }

    bool hvmem::try_close() noexcept {
        if (_busy)
            return false;
        if (closed())
            return true;
        operation_guard operation(_busy);
        if (!operation)
            return false;
        if (_phase == fwm_cpp_opening || _phase == fwm_cpp_quarantined)
            return false;
        if (!_coord.can_release(_record))
            return false;
        _phase = fwm_cpp_closing;
        if (!fwm_release(&_record)) {
            _phase = _record.quarantined ? fwm_cpp_quarantined : fwm_cpp_failed;
            return false;
        }
        _coord.released();
        _phase = fwm_cpp_closed;
        return true;
    }

    bool hvmem::retain() noexcept {
        operation_guard operation(_busy);
        if (!operation)
            return false;
        if (_phase != fwm_cpp_published && _phase != fwm_cpp_retained)
            return false;
        if (!_record.prepared || _record.quarantined || !_coord.can_retain(_record))
            return false;
        _phase = fwm_cpp_retained;
        return true;
    }

    bool hvmem::warm_reset(const uint8_t *code, size_t bytes) noexcept {
        operation_guard operation(_busy);
        if (!operation)
            return false;
#ifdef SYLE_M2_WINDOWS
            if (_phase != fwm_cpp_retained || _generation == UINT64_MAX || !_coord.can_retain(_record))
                return false;
            ++_generation;
            _phase = fwm_cpp_opening;
            if (!fwm_warm_reset(&_record, code, bytes)) {
                _phase = _record.quarantined ? fwm_cpp_quarantined : fwm_cpp_failed;
                return false;
            }
            // DMA mappings may intentionally remain owned across this path. Retain
            // the publication obligation even while no guest VMCS is attached.
            _phase = fwm_cpp_ready;
            return true;
#else
            (void)code;
            (void)bytes;
            return false;
#endif

    }

    fwm_cpp_info hvmem::query() const noexcept {
        return {_phase, _generation, _coord.published(), _coord.provider(), _coord.machine()};
    }
}  // namespace syle
