#include "vmem.hpp"

namespace {
    bool range(uint64_t base, uint64_t size) {
        const uint64_t limit = UINT64_C(1) << 48;
        return size && !(base & 4095) && !(size & 4095) && base < limit && size <= limit - base;
    }

    bool permissions(unsigned p) {
        return p && p <= 7 && (p & 1);
    }

    bool type(unsigned t) {
        return t == 0 || t == 1 || t == 4 || t == 5 || t == 6;
    }

    class busy_guard {
        public:
            explicit busy_guard(bool &b) : _busy(b) {
                _busy = true;
            }

            ~busy_guard() {
                _busy = false;
            }

        private:
            bool &_busy;
    };
}  // namespace

namespace syle {
    vmem::vmem(ept &tables, region_slot *slots, size_t capacity, const void *machine) noexcept
        : _ept(&tables), _regions(slots), _capacity(capacity), _machine(machine) {
        if (!slots || !capacity || !machine)
            __builtin_trap();
        for (size_t i = 0; i < capacity; ++i)
            if (slots[i].occupied)
                __builtin_trap();
    }

    const mem_region *vmem::find(uint64_t gpa) const noexcept {
        if (!_ept || _region_busy || _region_failed)
            return nullptr;
        for (size_t i = 0; i < _capacity; ++i) {
            const auto &slot = _regions[i];
            const auto &r = slot.region;
            if (slot.occupied && !slot.failed && gpa >= r.gpa && gpa - r.gpa < r.size)
                return &r;
        }
        return nullptr;
    }

    bool vmem::add(const mem_region &r) noexcept {
        if (!_ept || _ept->closed() || _region_failed)
            return false;
        if (_region_busy) {
            _region_failed = true;
            return false;
        }
        if ((r.kind != region_kind::ram && r.kind != region_kind::rom && r.kind != region_kind::mmio &&
             r.kind != region_kind::reserved) ||
            (r.backing.kind != backing_kind::contiguous && r.backing.kind != backing_kind::pages &&
             r.backing.kind != backing_kind::trapped) ||
            !range(r.gpa, r.size) || (r.backing.kind != backing_kind::trapped && !permissions(r.permissions)) ||
            !type(r.memory_type) ||
            (r.backing.kind == backing_kind::contiguous &&
             ((r.backing.hpa & 4095) || r.size > UINT64_MAX - r.backing.hpa)) ||
            (r.backing.kind == backing_kind::pages && !r.backing.resolve) ||
            (r.backing.cache_type && r.backing.kind != backing_kind::pages))
            return false;
        region_slot *free = nullptr;
        for (size_t i = 0; i < _capacity; ++i) {
            auto &slot = _regions[i];
            if (!slot.occupied) {
                if (!free)
                    free = &slot;
                continue;
            }
            const auto &old = slot.region;
            if (r.gpa < old.gpa + old.size && old.gpa < r.gpa + r.size)
                return false;
        }
        if (!free)
            return false;
        busy_guard guard(_region_busy);
        if (!_ept->can_edit())
            return false;
        if (r.backing.kind == backing_kind::trapped) {
            for (uint64_t offset = 0; offset < r.size; offset += 4096) {
                hv_ept_mapping mapping{};
                auto result = _ept->translate(r.gpa + offset, mapping);
                if (result != HV_EPT_ABSENT)
                    return false;
            }
        }
        // Register before mapping: a partial failure retains the backing binding.
        *free = {r, true, false};
        bool ok = true;
        if (r.backing.kind == backing_kind::contiguous)
            ok = _ept->map(r.gpa, r.backing.hpa, r.size, r.permissions, r.memory_type, r.large_pages) == HV_EPT_OK;
        else if (r.backing.kind == backing_kind::pages) {
            for (uint64_t offset = 0; offset < r.size; offset += 4096) {
                uint64_t hpa = 0;
                const unsigned cache =
                    r.backing.cache_type ? r.backing.cache_type(r.backing.context, offset) : r.memory_type;
                if (!r.backing.resolve(r.backing.context, offset, &hpa) || _region_failed ||
                    _ept->map(r.gpa + offset, hpa, 4096, r.permissions, cache, false) != HV_EPT_OK) {
                    ok = false;
                    break;
                }
            }
        } else if (r.backing.kind != backing_kind::trapped)
            ok = false;
        if (!ok || _region_failed) {
            free->failed = true;
            _region_failed = true;
            return false;
        }
        return true;
    }

    bool vmem::remove(uint64_t base) noexcept {
        if (!_ept || _region_failed)
            return false;
        if (_region_busy) {
            _region_failed = true;
            return false;
        }
        busy_guard guard(_region_busy);
        if (!_ept->can_edit())
            return false;
        for (size_t i = 0; i < _capacity; ++i) {
            auto &slot = _regions[i];
            const auto &r = slot.region;
            if (!slot.occupied || r.gpa != base)
                continue;
            if (r.backing.kind != backing_kind::trapped && _ept->unmap(r.gpa, r.size) != HV_EPT_OK) {
                _region_failed = true;
                slot.failed = true;
                return false;
            }
            // Keep the backend registered until stale translations are gone.
            if (!_ept->synchronize() || _region_failed) {
                _region_failed = true;
                slot.failed = true;
                return false;
            }
            slot = {};
            return true;
        }
        return false;
    }

    bool vmem::protect(uint64_t base, unsigned p) noexcept {
        if (!_ept || _region_failed || !permissions(p))
            return false;
        if (_region_busy) {
            _region_failed = true;
            return false;
        }
        busy_guard guard(_region_busy);
        if (!_ept->can_edit())
            return false;
        for (size_t i = 0; i < _capacity; ++i) {
            auto &slot = _regions[i];
            auto &r = slot.region;
            if (!slot.occupied || r.gpa != base)
                continue;
            if (r.backing.kind != backing_kind::trapped && _ept->protect(r.gpa, r.size, p) != HV_EPT_OK) {
                _region_failed = true;
                slot.failed = true;
                return false;
            }
            if (_region_failed)
                return false;
            r.permissions = p;
            return true;
        }
        return false;
    }

    bool vmem::refresh_types() noexcept {
        if (_region_busy || _region_failed || !_ept->can_edit())
            return false;
        busy_guard guard(_region_busy);
        for (size_t i = 0; i < _capacity; ++i) {
            auto &slot = _regions[i];
            const auto &r = slot.region;
            if (!slot.occupied || !r.backing.cache_type)
                continue;
            for (uint64_t off = 0; off < r.size; off += 4096) {
                hv_ept_mapping current{};
                uint64_t expected = 0;
                const unsigned cache = r.backing.cache_type(r.backing.context, off);
                if (!r.backing.resolve || !r.backing.resolve(r.backing.context, off, &expected) ||
                    _ept->translate(r.gpa + off, current) != HV_EPT_OK || current.hpa != expected ||
                    current.permissions != r.permissions || _ept->retype(r.gpa + off, 4096, cache) != HV_EPT_OK ||
                    _region_failed) {
                    slot.failed = true;
                    _region_failed = true;
                    return false;
                }
            }
        }
        return true;
    }

    bool vmem::synchronize() noexcept {
        return _ept && !_region_busy && !_region_failed && _ept->synchronize();
    }

    bool vmem::publish() noexcept {
        return _published = _ept && !_region_busy && !_region_failed && _ept->publish();
    }

    bool vmem::close_regions() noexcept {
        if (!_ept)
            return false;
        if (_region_busy) {
            _region_failed = true;
            return false;
        }
        busy_guard guard(_region_busy);
        if (!_ept->close())
            return false;
        for (size_t i = 0; i < _capacity; ++i)
            _regions[i] = {};
        _region_failed = false;
        _published = false;
        return true;
    }
}  // namespace syle
