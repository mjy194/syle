#include "vmem.hpp"

namespace syle {
    vmem::~vmem() noexcept {
        if (!closed())
            __builtin_trap();
    }

    bool vmem::try_close() noexcept {
        return close_regions();
    }

}  // namespace syle

namespace {
    bool range(uint64_t base, uint64_t size) noexcept {
        const uint64_t limit = UINT64_C(1) << 48;
        return size && !(base & 4095) && !(size & 4095) && base < limit && size <= limit - base;
    }

    bool permissions(unsigned p) noexcept {
        return p && p <= 7 && (p & 1);
    }

    bool type(unsigned t) noexcept {
        return t == 0 || t == 1 || t == 4 || t == 5 || t == 6;
    }

    class busy_guard {
        public:
            explicit busy_guard(bool &b) noexcept : _busy(b) {
                _busy = true;
            }

            ~busy_guard() noexcept {
                _busy = false;
            }

        private:
            bool &_busy;
    };
}  // namespace

namespace syle {
    vmem::vmem(domain::slat_view mmu, region_slot *slots, size_t capacity, const void *machine) noexcept
        : _mmu(mmu), _regions(slots), _capacity(capacity), _machine(machine) {
        if (!mmu.bound() || !slots || !capacity || !machine)
            __builtin_trap();
        for (size_t i = 0; i < capacity; ++i)
            if (slots[i].occupied)
                __builtin_trap();
    }

    const mem_region *vmem::find(uint64_t gpa) const noexcept {
        if (!_mmu.bound() || _region_busy || _region_failed)
            return nullptr;
        for (size_t i = 0; i < _capacity; ++i) {
            const auto &slot = _regions[i];
            const auto &r = slot.region;
            if (slot.occupied && !slot.failed && gpa >= r.gpa && gpa - r.gpa < r.size)
                return &r;
        }
        return nullptr;
    }

    bool vmem::has_trapped_aperture(uint64_t base, uint64_t size, uint64_t gpa) const noexcept {
        if (!_aperture || !_aperture->borrowed() || !ready())
            return false;
        const auto *r = find(gpa);
        if (!r || r->kind != region_kind::mmio || r->backing.kind != backing_kind::trapped ||
            !size || size > r->size || base < r->gpa || base - r->gpa > r->size - size)
            return false;
        // The caller already checked that the full access stays on this page.
        hv_mmu_map existing{};
        return _mmu.xlate(gpa, existing) == hv_mmu_rc::miss;
    }

    bool vmem::add(const mem_region &r) noexcept {
        detail::aperture_edit edit(_aperture);
        if (!edit)
            return false;
        const auto topology = _mmu.hold_topology_edit();
        if (!topology)
            return false;
        if (!_mmu.bound() || _mmu.closed() || _region_failed)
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
            (r.backing.kind == backing_kind::pages && !r.backing.resolve && !r.backing.page_at) ||
            (r.backing.cache_type && r.backing.kind != backing_kind::pages))
            return false;
        if (r.backing.kind != backing_kind::trapped && !_mmu.permits_mapping(topology, r.gpa, r.size))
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
        if (!_mmu.can_edit())
            return false;
        if (r.backing.kind == backing_kind::trapped) {
            for (uint64_t offset = 0; offset < r.size; offset += 4096) {
                hv_mmu_map mapping{};
                if (_mmu.xlate(r.gpa + offset, mapping) != hv_mmu_rc::miss)
                    return false;
            }
        }
        // Register before mapping: a partial failure retains the backing binding.
        *free = {r, true, false};
        bool ok = true;
        // A denial before the first insertion has no page-table side effects.
        // Keep the backing for teardown once any page could have been touched.
        const auto insert = [&](uint64_t off, uint64_t hpa, uint64_t size, uint8_t cache, bool large) {
            const auto rc = _mmu.map(r.gpa + off, hpa, size, static_cast<uint8_t>(r.permissions), cache, large);
            if (!off && rc == hv_mmu_rc::denied && !_region_failed) *free = {};
            return rc == hv_mmu_rc::ok;
        };
        if (r.backing.kind == backing_kind::contiguous)
            ok = insert(0, r.backing.hpa, r.size, static_cast<uint8_t>(r.memory_type), r.large_pages);
        else if (r.backing.kind == backing_kind::pages) {
            for (uint64_t offset = 0; offset < r.size; offset += 4096) {
                uint64_t hpa = 0;
                const unsigned cache =
                    r.backing.cache_type ? r.backing.cache_type(r.backing.context, offset) : r.memory_type;
                if (!type(cache) || !r.backing.resolve_page(offset, hpa) || _region_failed ||
                    !insert(offset, hpa, 4096, static_cast<uint8_t>(cache), false)) {
                    ok = false;
                    break;
                }
            }
        } else if (r.backing.kind != backing_kind::trapped)
            ok = false;
        if (!ok || _region_failed) {
            if (!free->occupied) return false;
            free->failed = true;
            _region_failed = true;
            return false;
        }
        return true;
    }

    bool vmem::map_ram(uint64_t gpa, const hv_phys_ext &ext, uint8_t perm, uint8_t mtype, bool large) noexcept {
        if (!range(gpa, ext.size) || (ext.pages && ext.page_at))
            return false;
        if (!ext.is_discrete()) {
            const mem_region region{gpa, ext.size, region_kind::ram, perm, mtype,
                                    {backing_kind::contiguous, ext.hpa}, large};
            return add(region);
        }
        if (ext.page_at) {
            const mem_region region{
                gpa,
                ext.size,
                region_kind::ram,
                perm,
                mtype,
                {backing_kind::pages, 0, const_cast<void *>(ext.page_ctx), nullptr, nullptr, ext.page_at,
                 ext.page_handle},
                false,
            };
            return add(region);
        }
        auto resolve_ext = [](void *ctx, uint64_t offset, uint64_t *hpa) noexcept -> bool {
            const auto *pages = static_cast<const uint64_t *>(ctx);
            if (!pages || !hpa || (offset & 4095))
                return false;
            *hpa = pages[offset / 4096];
            return *hpa != 0;
        };
        const mem_region region{
            gpa,
            ext.size,
            region_kind::ram,
            perm,
            mtype,
            {backing_kind::pages, 0, const_cast<uint64_t *>(ext.pages), resolve_ext, nullptr},
            false,
        };
        return add(region);
    }

    bool vmem::remove(uint64_t base) noexcept {
        detail::aperture_edit edit(_aperture);
        if (!edit)
            return false;
        const auto topology = _mmu.hold_topology_edit();
        if (!topology)
            return false;
        if (!_mmu.bound() || _region_failed)
            return false;
        if (_region_busy) {
            _region_failed = true;
            return false;
        }
        busy_guard guard(_region_busy);
        if (!_mmu.can_edit())
            return false;
        for (size_t i = 0; i < _capacity; ++i) {
            auto &slot = _regions[i];
            const auto &r = slot.region;
            if (!slot.occupied || r.gpa != base)
                continue;
            if (r.backing.kind != backing_kind::trapped && _mmu.unmap(r.gpa, r.size) != hv_mmu_rc::ok) {
                _region_failed = true;
                slot.failed = true;
                return false;
            }
            // Keep the backend registered until stale translations are gone.
            if (!_mmu.sync() || _region_failed) {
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
        detail::aperture_edit edit(_aperture);
        if (!edit)
            return false;
        const auto topology = _mmu.hold_topology_edit();
        if (!topology)
            return false;
        if (!_mmu.bound() || _region_failed || !permissions(p))
            return false;
        if (_region_busy) {
            _region_failed = true;
            return false;
        }
        busy_guard guard(_region_busy);
        if (!_mmu.can_edit())
            return false;
        for (size_t i = 0; i < _capacity; ++i) {
            auto &slot = _regions[i];
            auto &r = slot.region;
            if (!slot.occupied || r.gpa != base)
                continue;
            const auto rc = r.backing.kind == backing_kind::trapped ? hv_mmu_rc::ok :
                            _mmu.prot(r.gpa, r.size, static_cast<uint8_t>(p));
            if (rc == hv_mmu_rc::denied) return false;
            if (rc != hv_mmu_rc::ok) {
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

    bool vmem::retype(uint64_t base, uint8_t mtype) noexcept {
        detail::aperture_edit edit(_aperture);
        if (!edit)
            return false;
        const auto topology = _mmu.hold_topology_edit();
        if (!topology)
            return false;
        if (!_mmu.bound() || _region_failed || !type(mtype))
            return false;
        if (_region_busy) {
            _region_failed = true;
            return false;
        }
        busy_guard guard(_region_busy);
        if (!_mmu.can_edit())
            return false;
        for (size_t i = 0; i < _capacity; ++i) {
            auto &slot = _regions[i];
            auto &r = slot.region;
            if (!slot.occupied || r.gpa != base)
                continue;
            const auto rc = r.backing.kind == backing_kind::trapped ? hv_mmu_rc::ok :
                            _mmu.retype(r.gpa, r.size, mtype);
            if (rc == hv_mmu_rc::denied) return false;
            if (rc != hv_mmu_rc::ok) {
                _region_failed = true;
                slot.failed = true;
                return false;
            }
            if (_region_failed)
                return false;
            r.memory_type = mtype;
            return true;
        }
        return false;
    }

    bool vmem::refresh_types() noexcept {
        detail::aperture_edit edit(_aperture);
        if (!edit)
            return false;
        const auto topology = _mmu.hold_topology_edit();
        if (!topology)
            return false;
        if (_region_busy || _region_failed || !_mmu.can_edit())
            return false;
        busy_guard guard(_region_busy);
        for (size_t i = 0; i < _capacity; ++i) {
            auto &slot = _regions[i];
            const auto &r = slot.region;
            if (!slot.occupied || !r.backing.cache_type)
                continue;
            for (uint64_t off = 0; off < r.size; off += 4096) {
                hv_mmu_map current{};
                uint64_t expected = 0;
                const unsigned cache = r.backing.cache_type(r.backing.context, off);
                if (!type(cache) || !r.backing.resolve_page(off, expected) ||
                    _mmu.xlate(r.gpa + off, current) != hv_mmu_rc::ok || current.hpa != expected ||
                    current.perm != r.permissions ||
                    _mmu.retype(r.gpa + off, 4096, static_cast<uint8_t>(cache)) != hv_mmu_rc::ok || _region_failed) {
                    slot.failed = true;
                    _region_failed = true;
                    return false;
                }
            }
        }
        return true;
    }

    bool vmem::synchronize() noexcept {
        detail::aperture_edit edit(_aperture);
        if (!edit)
            return false;
        const auto topology = _mmu.hold_topology_edit();
        if (!topology)
            return false;
        return _mmu.bound() && !_region_busy && !_region_failed && _mmu.sync();
    }

    bool vmem::publish() noexcept {
        detail::aperture_edit edit(_aperture);
        if (!edit)
            return false;
        const auto topology = _mmu.hold_topology_edit();
        if (!topology)
            return false;
        return _published = _mmu.bound() && !_region_busy && !_region_failed && _mmu.pub();
    }

    bool vmem::close_regions() noexcept {
        detail::aperture_edit edit(_aperture);
        if (!edit)
            return false;
        const auto topology = _mmu.hold_topology_edit();
        if (!topology)
            return false;
        if (!_mmu.bound())
            return false;
        if (_region_busy) {
            _region_failed = true;
            return false;
        }
        busy_guard guard(_region_busy);
        if (!_mmu.try_close())
            return false;
        for (size_t i = 0; i < _capacity; ++i)
            _regions[i] = {};
        _region_failed = false;
        _published = false;
        return true;
    }
}  // namespace syle
