#include "hvmem.hpp"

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

}  // namespace

namespace syle {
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

    bool mem_coord::can_release() const noexcept {
        return _provider && (!_published || (_ops.can_release && _ops.can_release(_ops.context)));
    }

    bool mem_coord::can_retain() const noexcept {
        return _provider && (_ops.can_retain && _ops.can_retain(_ops.context));
    }

    void mem_coord::publish() noexcept {
        _published = true;
    }

    void mem_coord::released() noexcept {
        _published = false;
    }

    hvmem::hvmem(const physical_backing_ops &backing, mem_coord &coord) noexcept : _backing(backing), _coord(coord) {
        if (!backing.empty || !backing.ready || !backing.quarantined || !backing.release)
            __builtin_trap();
    }

    hvmem::~hvmem() noexcept {
        if (!closed())
            __builtin_trap();
    }

    bool hvmem::closed() const noexcept {
        return !_busy && (_phase == memory_phase::empty || _phase == memory_phase::closed) &&
               _backing.empty(_backing.context);
    }

    bool hvmem::can_reset(bool retained) const noexcept {
        return !_busy && (retained ? _phase == memory_phase::retained : closed());
    }

    bool hvmem::open(bool (*prepare)(void *), void *context) noexcept {
        if (!prepare || !closed() || !_coord.provider() || _generation == UINT64_MAX)
            return false;
        operation_guard operation(_busy);
        if (!operation)
            return false;
        _phase = memory_phase::opening;
        ++_generation;
        if (!prepare(context)) {
            // A provider may have released only a prefix during its own unwind.
            // Retain the same backing and callbacks until close succeeds.
            _phase = _backing.quarantined(_backing.context) ? memory_phase::quarantined : memory_phase::failed;
            return false;
        }
        _phase = memory_phase::ready;
        return true;
    }

    bool hvmem::publish() noexcept {
        operation_guard operation(_busy);
        if (!operation)
            return false;
        if (_phase != memory_phase::ready && _phase != memory_phase::published)
            return false;
        if (!_backing.ready(_backing.context) || _backing.quarantined(_backing.context))
            return false;
        _coord.publish();
        _phase = memory_phase::published;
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
        if (_phase == memory_phase::opening || _phase == memory_phase::quarantined)
            return false;
        if (!_coord.can_release())
            return false;
        _phase = memory_phase::closing;
        if (!_backing.release(_backing.context)) {
            _phase = _backing.quarantined(_backing.context) ? memory_phase::quarantined : memory_phase::failed;
            return false;
        }
        _coord.released();
        _phase = memory_phase::closed;
        return true;
    }

    bool hvmem::retain() noexcept {
        operation_guard operation(_busy);
        if (!operation)
            return false;
        if (_phase != memory_phase::published && _phase != memory_phase::retained)
            return false;
        if (!_backing.ready(_backing.context) || _backing.quarantined(_backing.context) || !_coord.can_retain())
            return false;
        _phase = memory_phase::retained;
        return true;
    }

    bool hvmem::reinitialize(bool (*prepare)(void *), void *context) noexcept {
        operation_guard operation(_busy);
        if (!operation)
            return false;
        if (!prepare || _phase != memory_phase::retained || _generation == UINT64_MAX || !_coord.can_retain())
            return false;
        ++_generation;
        _phase = memory_phase::opening;
        if (!prepare(context)) {
            _phase = _backing.quarantined(_backing.context) ? memory_phase::quarantined : memory_phase::failed;
            return false;
        }
        // DMA mappings may intentionally remain owned across this path. Retain
        // the publication obligation even while no guest VMCS is attached.
        _phase = memory_phase::ready;
        return true;
    }

    memory_status hvmem::query() const noexcept {
        return {_phase, _generation, _coord.published(), _coord.provider(), _coord.machine()};
    }
}  // namespace syle
