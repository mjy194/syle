#include "ept.hpp"

namespace {
    constexpr uint64_t page = 4096, large = 0x200000, gpa_limit = UINT64_C(1) << 48;
    constexpr uint64_t address_mask = UINT64_C(0x000ffffffffff000);

    bool range(uint64_t start, uint64_t size) {
        return size && !(start & 4095) && !(size & 4095) && start < gpa_limit && size <= gpa_limit - start;
    }

    bool valid(const hv_ept_view *v) {
        return v && v->root && v->pages.map && v->pages.owns && v->physical_bits >= 32 && v->physical_bits <= 52;
    }

    uint64_t *table(const hv_ept_view &v, uint64_t pa) {
        if (!pa || (pa & 4095) || (pa >> v.physical_bits) || !v.pages.owns(v.pages.context, pa))
            return nullptr;
        auto *result = v.pages.map(v.pages.context, pa);
        return result && !(reinterpret_cast<uintptr_t>(result) & 4095) ? result : nullptr;
    }

    unsigned shift(unsigned level) {
        return 12 + 9 * (level - 1);
    }

    unsigned index(uint64_t gpa, unsigned level) {
        return (gpa >> shift(level)) & 511;
    }

    // Baseline format: no A/D, mode-based execute or ignored software bits.
    bool entry_valid(const hv_ept_view &v, uint64_t value, unsigned level) {
        if (!value)
            return true;
        if (!(value & 1) || ((value & address_mask) >> v.physical_bits))
            return false;
        if (level == 1 || (level == 2 && (value & 128))) {
            if (level == 2 && !v.large_pages)
                return false;
            uint64_t expected{};
            return syle::vmx::ept::leaf(value & address_mask, v.physical_bits, shift(level), value & 7, (value >> 3) & 7,
                                   expected) &&
                   expected == value;
        }
        return !(value & ~(address_mask | UINT64_C(7))) && (value & 7) == 7;
    }

    struct location {
            uint64_t *entry;
            unsigned level;
    };

    hv_ept_result locate(const hv_ept_view &v, uint64_t gpa, location &out) {
        uint64_t pa = v.root;
        for (unsigned level = 4; level; --level) {
            auto *entries = table(v, pa);
            if (!entries)
                return HV_EPT_RESOURCE;
            auto *entry = &entries[index(gpa, level)];
            uint64_t value = *entry;
            if (!entry_valid(v, value, level))
                return HV_EPT_CORRUPT;
            out = {entry, level};
            if (!value)
                return HV_EPT_ABSENT;
            if (level == 1 || (level == 2 && (value & 128)))
                return HV_EPT_OK;
            pa = value & address_mask;
        }
        return HV_EPT_CORRUPT;
    }

    uint64_t allocate(const hv_ept_view &v, unsigned level, uint64_t gpa, uint64_t *&mapped) {
        if (!v.pages.allocate)
            return 0;
        uint64_t pa = v.pages.allocate(v.pages.context, level, gpa);
        mapped = table(v, pa);
        if (!mapped)
            return 0;
        // Provider must return fresh zeroed storage, never a live table.
        for (unsigned i = 0; i < 512; ++i)
            if (mapped[i])
                return 0;
        return pa;
    }

    hv_ept_result target(hv_ept_view &v, uint64_t gpa, unsigned wanted, uint64_t *&result) {
        uint64_t pa = v.root;
        for (unsigned level = 4; level >= wanted; --level) {
            auto *entries = table(v, pa);
            if (!entries)
                return HV_EPT_RESOURCE;
            auto *entry = &entries[index(gpa, level)];
            if (!entry_valid(v, *entry, level))
                return HV_EPT_CORRUPT;
            if (level == wanted) {
                result = entry;
                return *entry ? HV_EPT_CONFLICT : HV_EPT_OK;
            }
            if (!*entry) {
                uint64_t *child;
                uint64_t child_pa = allocate(v, level - 1, gpa, child);
                if (!child_pa)
                    return HV_EPT_RESOURCE;
                *entry = child_pa | 7;
            } else if (*entry & 128)
                return HV_EPT_CONFLICT;
            pa = *entry & address_mask;
        }
        return HV_EPT_CORRUPT;
    }

    hv_ept_result split(hv_ept_view &v, uint64_t gpa, location &at) {
        uint64_t original = *at.entry, *entries;
        uint64_t pa = allocate(v, 1, gpa, entries);
        if (!pa)
            return HV_EPT_RESOURCE;
        for (unsigned i = 0; i < 512; ++i)
            entries[i] = ((original & address_mask) + i * page) | (original & ~(address_mask | UINT64_C(128)));
        *at.entry = pa | 7;
        at = {&entries[index(gpa, 1)], 1};
        return HV_EPT_OK;
    }
    enum class edit { remove, permissions, type };

    hv_ept_result modify(hv_ept_view *v, uint64_t gpa, uint64_t size, edit operation, unsigned value) {
        uint64_t sample;
        if (!valid(v) || !range(gpa, size) ||
            (operation == edit::permissions && !syle::vmx::ept::leaf(0, v->physical_bits, 12, value, 6, sample)) ||
            (operation == edit::type && !syle::vmx::ept::leaf(0, v->physical_bits, 12, 1, value, sample)))
            return HV_EPT_INVALID;
        // Missing mappings are rejected before the first modification.
        for (uint64_t off = 0; off < size;) {
            location at{};
            auto r = locate(*v, gpa + off, at);
            if (r != HV_EPT_OK)
                return r;
            uint64_t step = UINT64_C(1) << shift(at.level);
            step -= ((gpa + off) & (step - 1));
            off += step < size - off ? step : size - off;
        }
        for (uint64_t off = 0; off < size;) {
            uint64_t current = gpa + off;
            location at{};
            auto r = locate(*v, current, at);
            if (r != HV_EPT_OK)
                return r;
            if (at.level == 2 && ((current & (large - 1)) || size - off < large)) {
                r = split(*v, current, at);
                if (r != HV_EPT_OK)
                    return r;
            }
            if (operation == edit::remove)
                *at.entry = 0;
            else if (operation == edit::permissions)
                *at.entry = (*at.entry & ~UINT64_C(7)) | value;
            else
                *at.entry = (*at.entry & ~UINT64_C(0x38)) | (static_cast<uint64_t>(value) << 3);
            off += UINT64_C(1) << shift(at.level);
        }
        return HV_EPT_OK;
    }
}  // namespace

hv_ept_result hv_ept_query(const hv_ept_view *v, uint64_t gpa, hv_ept_mapping *out) {
    if (!valid(v) || !out || gpa >= gpa_limit)
        return HV_EPT_INVALID;
    location at{};
    auto r = locate(*v, gpa, at);
    if (r != HV_EPT_OK)
        return r;
    unsigned bits = shift(at.level);
    uint64_t value = *at.entry;
    *out = {(value & address_mask) + (gpa & ((UINT64_C(1) << bits) - 1)), bits, static_cast<unsigned>(value & 7),
            static_cast<unsigned>((value >> 3) & 7)};
    return HV_EPT_OK;
}

hv_ept_result hv_ept_map(hv_ept_view *v, uint64_t gpa, uint64_t hpa, uint64_t size, unsigned permissions, unsigned type,
                         bool use_large) {
    uint64_t sample;
    if (!valid(v) || !range(gpa, size) || !syle::vmx::ept::leaf(hpa, v->physical_bits, 12, permissions, type, sample) ||
        size > (UINT64_C(1) << v->physical_bits) - hpa)
        return HV_EPT_INVALID;
    for (uint64_t off = 0; off < size;) {
        location at{};
        auto r = locate(*v, gpa + off, at);
        if (r == HV_EPT_OK)
            return HV_EPT_CONFLICT;
        if (r != HV_EPT_ABSENT)
            return r;
        const uint64_t span = UINT64_C(1) << shift(at.level);
        const uint64_t step = span - ((gpa + off) & (span - 1));
        off += step < size - off ? step : size - off;
    }
    for (uint64_t off = 0; off < size;) {
        unsigned level = use_large && v->large_pages && !((gpa + off) & (large - 1)) && !((hpa + off) & (large - 1)) &&
                                 size - off >= large
                             ? 2
                             : 1;
        uint64_t *entry;
        auto r = target(*v, gpa + off, level, entry);
        // A retained empty PT can be reused without replacing/freeing it.
        if (r == HV_EPT_CONFLICT && level == 2) {
            level = 1;
            r = target(*v, gpa + off, level, entry);
        }
        if (r != HV_EPT_OK)
            return r;
        if (!syle::vmx::ept::leaf(hpa + off, v->physical_bits, shift(level), permissions, type, *entry))
            return HV_EPT_CORRUPT;
        off += UINT64_C(1) << shift(level);
    }
    return HV_EPT_OK;
}

hv_ept_result hv_ept_unmap(hv_ept_view *v, uint64_t gpa, uint64_t size) {
    return modify(v, gpa, size, edit::remove, 0);
}

hv_ept_result hv_ept_protect(hv_ept_view *v, uint64_t gpa, uint64_t size, unsigned p) {
    return modify(v, gpa, size, edit::permissions, p);
}

hv_ept_result hv_ept_retype(hv_ept_view *v, uint64_t gpa, uint64_t size, unsigned t) {
    return modify(v, gpa, size, edit::type, t);
}

namespace syle::vmx {
    bool ept::initialize(const ept_caps &caps, const hv_ept_pages &pages, const ept_control &control) noexcept {
        if (_initialized || !pages.allocate || !pages.map || !pages.owns || !control.quiescent || !control.invalidate ||
            !control.detached || !control.release_tables || !caps.walk4 || !caps.writeback || !caps.invept ||
            caps.physical_bits < 32 || caps.physical_bits > 52)
            return false;
        _control = control;
        _initialized = true;
        _busy = true;
        if (!_control.quiescent(_control.context)) {
            _initialized = false;
            _busy = false;
            return false;
        }
        _view = {pages, 0, caps.physical_bits, caps.large_pages};
        uint64_t *root;
        _view.root = allocate(_view, 4, 0, root);
        _failed = !_view.root;
        _busy = false;
        return !_failed;
    }

    bool ept::begin() noexcept {
        if (_busy) {
            _failed = true;
            return false;
        }
        if (!_initialized || _failed || _closing)
            return false;
        _busy = true;
        if (!_control.quiescent(_control.context) || _failed) {
            _busy = false;
            return false;
        }
        return true;
    }

    hv_ept_result ept::finish(hv_ept_result r) noexcept {
        if (r == HV_EPT_OK || r == HV_EPT_RESOURCE || r == HV_EPT_CORRUPT)
            _dirty = true;
        if (r == HV_EPT_RESOURCE || r == HV_EPT_CORRUPT)
            _failed = true;
        _busy = false;
        return _failed ? HV_EPT_RESOURCE : r;
    }

    hv_ept_result ept::map(uint64_t g, uint64_t h, uint64_t n, unsigned p, unsigned t, bool large) noexcept {
        if (!begin())
            return HV_EPT_INVALID;
        return finish(hv_ept_map(&_view, g, h, n, p, t, large));
    }

    hv_ept_result ept::unmap(uint64_t g, uint64_t n) noexcept {
        if (!begin())
            return HV_EPT_INVALID;
        return finish(hv_ept_unmap(&_view, g, n));
    }

    hv_ept_result ept::protect(uint64_t g, uint64_t n, unsigned p) noexcept {
        if (!begin())
            return HV_EPT_INVALID;
        return finish(hv_ept_protect(&_view, g, n, p));
    }

    hv_ept_result ept::retype(uint64_t g, uint64_t n, unsigned t) noexcept {
        if (!begin())
            return HV_EPT_INVALID;
        return finish(hv_ept_retype(&_view, g, n, t));
    }

    hv_ept_result ept::translate(uint64_t g, hv_ept_mapping &out) const noexcept {
        return !_initialized || _busy || _closing || _failed ? HV_EPT_INVALID : hv_ept_query(&_view, g, &out);
    }

    bool ept::can_edit() noexcept {
        if (!begin())
            return false;
        _busy = false;
        return true;
    }

    bool ept::synchronize() noexcept {
        if (!begin())
            return false;
        bool ok = !_dirty || !_used || _control.invalidate(_control.context, eptp());
        if (ok && !_failed)
            _dirty = false;
        _busy = false;
        return ok && !_failed;
    }

    bool ept::publish() noexcept {
        if (!synchronize() || !_view.root || _failed || _dirty || _closing)
            return false;
        _used = true;
        return true;
    }

    bool ept::close() noexcept {
        if (_busy) {
            _failed = true;
            return false;
        }
        if (!_initialized)
            return true;
        _busy = true;
        if (!_control.quiescent(_control.context) || !_control.detached(_control.context)) {
            _busy = false;
            return false;
        }
        _closing = true;
        if (!_close_invalidated) {
            if (_used && !_control.invalidate(_control.context, eptp())) {
                _busy = false;
                return false;
            }
            _close_invalidated = true;
        }
        if (!_control.release_tables(_control.context)) {
            _busy = false;
            return false;
        }
        _view = {};
        _control = {};
        _initialized = _used = _dirty = _failed = _closing = _busy = _close_invalidated = false;
        return true;
    }
}  // namespace syle::vmx
