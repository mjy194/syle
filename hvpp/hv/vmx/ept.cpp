#include "ept.hpp"
#include "../mmu.hpp"
#include "hw/locking.hpp"

#include <new>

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

namespace syle::vmx {

    namespace {
        constexpr size_t kMaxEptSpaces = 16;
        constexpr size_t kMaxEptPagesPerSpace = 128;

        hv_mmu_rc to_mmu_rc(hv_ept_result r) noexcept {
            switch (r) {
                case HV_EPT_OK: return hv_mmu_rc::ok;
                case HV_EPT_INVALID: return hv_mmu_rc::inval;
                case HV_EPT_CONFLICT: return hv_mmu_rc::conflict;
                case HV_EPT_ABSENT: return hv_mmu_rc::miss;
                case HV_EPT_RESOURCE: return hv_mmu_rc::oom;
                default: return hv_mmu_rc::fail;
            }
        }

        struct ept_page_entry {
                uint64_t hpa{};
                void *va{};
                bool live{};
        };

        struct ept_space_slot {
                static constexpr uint8_t kStateFree = 0u;
                static constexpr uint8_t kStateClaiming = 1u;
                static constexpr uint8_t kStateActive = 2u;
                static constexpr uint8_t kStateClosing = 3u;
                static constexpr uint8_t kStateDestroying = 4u;
                static constexpr uint8_t kStateQuarantined = 5u;

                uint8_t state{};
                uint16_t space_id{};
                uint32_t lookup_refs{};
                uint64_t root_pa{};
                uint64_t root_token{};
                page_allocator_ops pages{};
                smp_ops smp{};
                ept_page_entry table_pages[kMaxEptPagesPerSpace]{};
                size_t page_count{};
                uint32_t attached_vcpus{};
                uint32_t bound_vcpus{};
                static constexpr uint32_t kExecEditBit = UINT32_C(1) << 31;
                uint32_t exec_state{};
                uint32_t stage2_generation{};
                bool stage2_quarantined{};
                uint32_t synced_generation[kHvMaxPcpus]{};
                alignas(vmx::ept) uint8_t ept_storage[sizeof(vmx::ept)]{};
                bool ept_constructed{};
                bool external_backing{};
                uint64_t active_view_token{};
                ept_control external_ctrl{};
                stage2_table_ops external_tables{};
                stage2_control_ops external_ctrl_ops{};

                vmx::ept &ept_obj() noexcept {
                    return *__builtin_launder(reinterpret_cast<vmx::ept *>(ept_storage));
                }

                const vmx::ept &ept_obj() const noexcept {
                    return *__builtin_launder(reinterpret_cast<const vmx::ept *>(ept_storage));
                }
        };

        constinit spin_lock g_ept_table_lock{};
        constinit ept_space_slot g_ept_spaces[kMaxEptSpaces]{};

        constinit uint64_t g_next_view_token{};

        uint64_t alloc_view_token() noexcept {
            uint64_t cur = __atomic_load_n(&g_next_view_token, __ATOMIC_RELAXED);
            for (;;) {
                if (cur == UINT64_MAX)
                    return 0u;
                const uint64_t next = cur + 1u;
                if (__atomic_compare_exchange_n(&g_next_view_token, &cur, next, false, __ATOMIC_ACQ_REL,
                                                __ATOMIC_RELAXED))
                    return next;
            }
        }

        bool slot_view_valid(const void *raw, uint64_t token) noexcept {
            if (!raw || token == 0u)
                return false;
            const auto &slot = *static_cast<const ept_space_slot *>(raw);
            return __atomic_load_n(&slot.state, __ATOMIC_ACQUIRE) == ept_space_slot::kStateActive &&
                   slot.ept_constructed && slot.external_backing &&
                   __atomic_load_n(&slot.active_view_token, __ATOMIC_ACQUIRE) == token;
        }

        uint32_t slot_running_vcpus(const ept_space_slot &slot) noexcept {
            return __atomic_load_n(&slot.exec_state, __ATOMIC_ACQUIRE) & ~ept_space_slot::kExecEditBit;
        }

        struct ept_edit_guard {
                ept_space_slot *slot{};
                bool acquired{};

                explicit ept_edit_guard(ept_space_slot *in_slot) noexcept : slot(in_slot) {
                    if (!slot)
                        return;
                    uint32_t expected = 0u;
                    acquired = __atomic_compare_exchange_n(&slot->exec_state, &expected,
                                                           ept_space_slot::kExecEditBit, false, __ATOMIC_ACQ_REL,
                                                           __ATOMIC_ACQUIRE);
                }

                ~ept_edit_guard() noexcept {
                    if (acquired && slot)
                        __atomic_store_n(&slot->exec_state, 0u, __ATOMIC_RELEASE);
                }

                ept_edit_guard(const ept_edit_guard &) = delete;
                ept_edit_guard &operator=(const ept_edit_guard &) = delete;
        };

        void mark_broadcast_synced(ept_space_slot &slot) noexcept;

        hv_status close_managed_ept_slot(ept_space_slot &slot) noexcept {
            {
                spin_guard lk(g_ept_table_lock);
                if (slot.state == ept_space_slot::kStateFree)
                    return hv_status::invalid_state;
                if (slot.state != ept_space_slot::kStateActive)
                    return hv_status::busy;
                if (!slot.ept_constructed || !slot.external_backing)
                    return hv_status::invalid_state;
                if (slot.lookup_refs != 0u ||
                    __atomic_load_n(&slot.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&slot.bound_vcpus, __ATOMIC_ACQUIRE) != 0u)
                    return hv_status::busy;
                __atomic_store_n(&slot.state, ept_space_slot::kStateClosing, __ATOMIC_RELEASE);
            }
            auto restore_active = [&]() noexcept {
                spin_guard lk(g_ept_table_lock);
                __atomic_store_n(&slot.state, ept_space_slot::kStateActive, __ATOMIC_RELEASE);
            };
            ept_edit_guard guard(&slot);
            if (!guard.acquired) {
                restore_active();
                return hv_status::busy;
            }
            if (!slot.ept_obj().closed() && !slot.ept_obj().close()) {
                __atomic_store_n(&slot.stage2_quarantined, true, __ATOMIC_RELEASE);
                restore_active();
                return hv_status::hw_fault;
            }
            {
                spin_guard lk(g_ept_table_lock);
                slot.root_pa = 0u;
                __atomic_store_n(&slot.root_token, UINT64_C(0), __ATOMIC_RELEASE);
                slot.external_ctrl = {};
                slot.external_tables = {};
                slot.external_ctrl_ops = {};
                __atomic_store_n(&slot.state, ept_space_slot::kStateActive, __ATOMIC_RELEASE);
            }
            return hv_status::ok;
        }

        constinit const hv_mmu_ops g_stage2_borrowed_mmu_ops{
            [](void *ctx, uint64_t gpa, uint64_t hpa, uint64_t sz, uint8_t perm, uint8_t mtype,
               bool large) noexcept {
                auto *slot = static_cast<ept_space_slot *>(ctx);
                ept_edit_guard guard(slot);
                if (!guard.acquired)
                    return hv_mmu_rc::inval;
                const auto r = slot->ept_obj().map(gpa, hpa, sz, perm, mtype, large);
                if (r == HV_EPT_OK)
                    __atomic_add_fetch(&slot->stage2_generation, 1u, __ATOMIC_ACQ_REL);
                return to_mmu_rc(r);
            },
            [](void *ctx, uint64_t gpa, uint64_t sz) noexcept {
                auto *slot = static_cast<ept_space_slot *>(ctx);
                ept_edit_guard guard(slot);
                if (!guard.acquired)
                    return hv_mmu_rc::inval;
                const auto r = slot->ept_obj().unmap(gpa, sz);
                if (r == HV_EPT_OK)
                    __atomic_add_fetch(&slot->stage2_generation, 1u, __ATOMIC_ACQ_REL);
                return to_mmu_rc(r);
            },
            [](void *ctx, uint64_t gpa, uint64_t sz, uint8_t perm) noexcept {
                auto *slot = static_cast<ept_space_slot *>(ctx);
                ept_edit_guard guard(slot);
                if (!guard.acquired)
                    return hv_mmu_rc::inval;
                const auto r = slot->ept_obj().protect(gpa, sz, perm);
                if (r == HV_EPT_OK)
                    __atomic_add_fetch(&slot->stage2_generation, 1u, __ATOMIC_ACQ_REL);
                return to_mmu_rc(r);
            },
            [](void *ctx, uint64_t gpa, uint64_t sz, uint8_t mtype) noexcept {
                auto *slot = static_cast<ept_space_slot *>(ctx);
                ept_edit_guard guard(slot);
                if (!guard.acquired)
                    return hv_mmu_rc::inval;
                const auto r = slot->ept_obj().retype(gpa, sz, mtype);
                if (r == HV_EPT_OK)
                    __atomic_add_fetch(&slot->stage2_generation, 1u, __ATOMIC_ACQ_REL);
                return to_mmu_rc(r);
            },
            [](const void *ctx, uint64_t gpa, hv_mmu_map &out) noexcept {
                hv_ept_mapping m{};
                const auto r = static_cast<const ept_space_slot *>(ctx)->ept_obj().translate(gpa, m);
                if (r == HV_EPT_OK)
                    out = {m.hpa, static_cast<uint8_t>(m.page_shift), static_cast<uint8_t>(m.permissions),
                           static_cast<uint8_t>(m.memory_type)};
                return to_mmu_rc(r);
            },
            [](void *ctx) noexcept {
                auto *slot = static_cast<ept_space_slot *>(ctx);
                ept_edit_guard guard(slot);
                return guard.acquired && slot->ept_obj().can_edit();
            },
            [](void *ctx) noexcept {
                auto *slot = static_cast<ept_space_slot *>(ctx);
                ept_edit_guard guard(slot);
                if (!guard.acquired || !slot->ept_obj().synchronize())
                    return false;
                mark_broadcast_synced(*slot);
                return true;
            },
            [](void *ctx) noexcept {
                auto *slot = static_cast<ept_space_slot *>(ctx);
                ept_edit_guard guard(slot);
                if (!guard.acquired || !slot->ept_obj().publish())
                    return false;
                mark_broadcast_synced(*slot);
                return true;
            },
            [](void *ctx) noexcept {
                auto *slot = static_cast<ept_space_slot *>(ctx);
                return close_managed_ept_slot(*slot) == hv_status::ok;
            },
            [](const void *ctx) noexcept { return static_cast<const ept_space_slot *>(ctx)->ept_obj().ready(); },
            [](const void *ctx) noexcept { return static_cast<const ept_space_slot *>(ctx)->ept_obj().failed(); },
            [](const void *ctx) noexcept { return static_cast<const ept_space_slot *>(ctx)->ept_obj().closed(); },
            [](const void *ctx) noexcept {
                return static_cast<const ept_space_slot *>(ctx)->ept_obj().eptp() & ~UINT64_C(0xfff);
            },
        };

        struct ept_slot_ref {
                ept_space_slot *slot{};

                ept_slot_ref() noexcept = default;
                explicit ept_slot_ref(ept_space_slot *in_slot) noexcept : slot(in_slot) {}
                ~ept_slot_ref() noexcept { release(); }

                void release() noexcept {
                    if (!slot)
                        return;
                    spin_guard lk(g_ept_table_lock);
                    if (slot->lookup_refs > 0u)
                        --slot->lookup_refs;
                    slot = nullptr;
                }

                ept_space_slot *get() const noexcept { return slot; }
                explicit operator bool() const noexcept { return slot != nullptr; }
                ept_slot_ref(const ept_slot_ref &) = delete;
                ept_slot_ref &operator=(const ept_slot_ref &) = delete;
        };

        ept_slot_ref acquire_ept_slot_by_root(uint64_t root_pa) noexcept {
            if (root_pa == 0)
                return {};
            spin_guard lk(g_ept_table_lock);
            for (size_t i = 0; i < kMaxEptSpaces; ++i) {
                auto &s = g_ept_spaces[i];
                if (s.state == ept_space_slot::kStateActive && s.ept_constructed && s.root_pa == root_pa) {
                    ++s.lookup_refs;
                    return ept_slot_ref(&s);
                }
            }
            return {};
        }

        ept_slot_ref acquire_ept_slot_by_token(uint16_t space_id, uint64_t root_token) noexcept {
            if (root_token == 0)
                return {};
            spin_guard lk(g_ept_table_lock);
            for (size_t i = 0; i < kMaxEptSpaces; ++i) {
                auto &s = g_ept_spaces[i];
                if (s.state == ept_space_slot::kStateActive && s.ept_constructed && s.space_id == space_id &&
                    s.root_token == root_token) {
                    ++s.lookup_refs;
                    return ept_slot_ref(&s);
                }
            }
            return {};
        }

        ept_slot_ref acquire_managed_ept_slot(uint32_t slot_idx) noexcept {
            if (slot_idx >= kMaxEptSpaces)
                return {};
            spin_guard lk(g_ept_table_lock);
            auto &s = g_ept_spaces[slot_idx];
            if (s.state == ept_space_slot::kStateActive && s.ept_constructed && s.external_backing) {
                ++s.lookup_refs;
                return ept_slot_ref(&s);
            }
            return {};
        }

        ept_space_slot *tracked_ept_slot(int32_t idx, uint64_t root_token) noexcept {
            if (idx < 0 ||
                static_cast<size_t>(idx) >= kMaxEptSpaces)
                return nullptr;
            auto &slot = g_ept_spaces[static_cast<size_t>(idx)];
            const uint8_t st = __atomic_load_n(&slot.state, __ATOMIC_ACQUIRE);
            if (st == ept_space_slot::kStateFree || st == ept_space_slot::kStateClaiming ||
                !slot.ept_constructed ||
                __atomic_load_n(&slot.root_token, __ATOMIC_ACQUIRE) != root_token)
                return nullptr;
            return &slot;
        }

        uint64_t slot_allocate_page(void *raw, unsigned, uint64_t) noexcept {
            auto &slot = *static_cast<ept_space_slot *>(raw);
            if (!slot.pages.alloc_page)
                return 0;
            size_t target = kMaxEptPagesPerSpace;
            for (size_t i = 0; i < slot.page_count; ++i) {
                if (!slot.table_pages[i].live) {
                    target = i;
                    break;
                }
            }
            if (target == kMaxEptPagesPerSpace) {
                if (slot.page_count >= kMaxEptPagesPerSpace)
                    return 0;
                target = slot.page_count;
            }
            uint64_t hpa = 0;
            void *va = nullptr;
            if (!slot.pages.alloc_page(slot.pages.ctx, hpa, va))
                return 0;
            if (hpa == 0 || (hpa & 0xfffu) != 0 || !va || (reinterpret_cast<uintptr_t>(va) & 0xfffu) != 0)
                return 0;
            for (size_t i = 0; i < slot.page_count; ++i) {
                if (slot.table_pages[i].live && slot.table_pages[i].hpa == hpa)
                    return 0;
            }
            auto *words = static_cast<uint64_t *>(va);
            for (size_t i = 0; i < 512; ++i)
                words[i] = 0;
            slot.table_pages[target] = {hpa, va, true};
            if (target == slot.page_count)
                ++slot.page_count;
            return hpa;
        }

        uint64_t *slot_map_page(void *raw, uint64_t pa) noexcept {
            auto &slot = *static_cast<ept_space_slot *>(raw);
            for (size_t i = 0; i < slot.page_count; ++i) {
                if (slot.table_pages[i].live && slot.table_pages[i].hpa == pa)
                    return static_cast<uint64_t *>(slot.table_pages[i].va);
            }
            return nullptr;
        }

        bool slot_owns_page(void *raw, uint64_t pa) noexcept {
            return slot_map_page(raw, pa) != nullptr;
        }

        bool slot_quiescent(void *raw) noexcept {
            const auto &slot = *static_cast<const ept_space_slot *>(raw);
            return slot_running_vcpus(slot) == 0u;
        }

        bool slot_detached(void *raw) noexcept {
            const auto &slot = *static_cast<const ept_space_slot *>(raw);
            return __atomic_load_n(&slot.bound_vcpus, __ATOMIC_ACQUIRE) == 0u &&
                   __atomic_load_n(&slot.attached_vcpus, __ATOMIC_ACQUIRE) == 0u &&
                   slot_running_vcpus(slot) == 0u;
        }

        void mark_broadcast_synced(ept_space_slot &slot) noexcept {
            const uint32_t gen = __atomic_load_n(&slot.stage2_generation, __ATOMIC_ACQUIRE);
            if (gen == 0u)
                return;
            uint32_t count = kHvMaxPcpus;
            if (slot.smp.pcpu_count) {
                const uint32_t online = slot.smp.pcpu_count(slot.smp.ctx);
                count = (online < kHvMaxPcpus) ? online : kHvMaxPcpus;
            }
            for (uint32_t i = 0u; i < count; ++i)
                __atomic_store_n(&slot.synced_generation[i], gen, __ATOMIC_RELEASE);
        }

        bool slot_invalidate(void *raw, uint64_t eptp) noexcept {
            auto &slot = *static_cast<ept_space_slot *>(raw);
            if (!slot.smp.broadcast_invept)
                return false;
            if (!slot.smp.broadcast_invept(slot.smp.ctx, slot.space_id, eptp))
                return false;
            mark_broadcast_synced(slot);
            return true;
        }

        bool slot_release_tables(void *raw) noexcept {
            auto &slot = *static_cast<ept_space_slot *>(raw);
            if (!slot.pages.try_free_page && !slot.pages.free_page)
                return false;
            size_t kept = 0u;
            for (size_t i = 0; i < slot.page_count; ++i) {
                if (!slot.table_pages[i].live) {
                    slot.table_pages[i] = {};
                    continue;
                }
                bool freed = false;
                if (slot.pages.try_free_page) {
                    freed = slot.pages.try_free_page(slot.pages.ctx, slot.table_pages[i].hpa, slot.table_pages[i].va);
                } else {
                    slot.pages.free_page(slot.pages.ctx, slot.table_pages[i].hpa, slot.table_pages[i].va);
                    freed = true;
                }
                if (freed) {
                    slot.table_pages[i] = {};
                } else {
                    if (kept != i) {
                        slot.table_pages[kept] = slot.table_pages[i];
                        slot.table_pages[i] = {};
                    }
                    ++kept;
                }
            }
            slot.page_count = kept;
            return kept == 0u;
        }

        uint64_t slot_external_alloc(void *raw, unsigned level, uint64_t hint) {
            const auto &slot = *static_cast<const ept_space_slot *>(raw);
            return slot.external_tables.allocate
                       ? slot.external_tables.allocate(slot.external_tables.ctx, level, hint)
                       : 0u;
        }

        uint64_t *slot_external_map(void *raw, uint64_t pa) {
            const auto &slot = *static_cast<const ept_space_slot *>(raw);
            return slot.external_tables.map ? slot.external_tables.map(slot.external_tables.ctx, pa) : nullptr;
        }

        bool slot_external_owns(void *raw, uint64_t pa) {
            const auto &slot = *static_cast<const ept_space_slot *>(raw);
            return slot.external_tables.owns ? slot.external_tables.owns(slot.external_tables.ctx, pa) : false;
        }

        bool slot_external_ops_quiescent(void *raw) {
            const auto &slot = *static_cast<const ept_space_slot *>(raw);
            if (slot_running_vcpus(slot) != 0u || !slot.external_ctrl_ops.quiescent)
                return false;
            return slot.external_ctrl_ops.quiescent(slot.external_ctrl_ops.ctx);
        }

        bool slot_external_ops_detached(void *raw) {
            const auto &slot = *static_cast<const ept_space_slot *>(raw);
            if (__atomic_load_n(&slot.bound_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                __atomic_load_n(&slot.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                slot_running_vcpus(slot) != 0u || !slot.external_ctrl_ops.detached)
                return false;
            return slot.external_ctrl_ops.detached(slot.external_ctrl_ops.ctx);
        }

        bool slot_external_ops_invalidate(void *raw, uint64_t eptp) {
            auto &slot = *static_cast<ept_space_slot *>(raw);
            if (!slot.external_ctrl_ops.invalidate)
                return false;
            if (!slot.external_ctrl_ops.invalidate(slot.external_ctrl_ops.ctx, eptp))
                return false;
            mark_broadcast_synced(slot);
            return true;
        }

        bool slot_external_ops_release_tables(void *raw) {
            auto &slot = *static_cast<ept_space_slot *>(raw);
            if (__atomic_load_n(&slot.bound_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                __atomic_load_n(&slot.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                slot_running_vcpus(slot) != 0u ||
                !slot.external_ctrl_ops.release_tables)
                return false;
            return slot.external_ctrl_ops.release_tables(slot.external_ctrl_ops.ctx);
        }

        bool slot_external_quiescent(void *raw) noexcept {
            const auto &slot = *static_cast<const ept_space_slot *>(raw);
            if (slot_running_vcpus(slot) != 0u || !slot.external_ctrl.quiescent)
                return false;
            return slot.external_ctrl.quiescent(slot.external_ctrl.context);
        }

        bool slot_external_detached(void *raw) noexcept {
            const auto &slot = *static_cast<const ept_space_slot *>(raw);
            if (__atomic_load_n(&slot.bound_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                __atomic_load_n(&slot.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                slot_running_vcpus(slot) != 0u || !slot.external_ctrl.detached)
                return false;
            return slot.external_ctrl.detached(slot.external_ctrl.context);
        }

        bool slot_external_invalidate(void *raw, uint64_t eptp) noexcept {
            auto &slot = *static_cast<ept_space_slot *>(raw);
            if (!slot.external_ctrl.invalidate)
                return false;
            if (!slot.external_ctrl.invalidate(slot.external_ctrl.context, eptp))
                return false;
            mark_broadcast_synced(slot);
            return true;
        }

        bool slot_external_release_tables(void *raw) noexcept {
            auto &slot = *static_cast<ept_space_slot *>(raw);
            if (__atomic_load_n(&slot.bound_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                __atomic_load_n(&slot.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                slot_running_vcpus(slot) != 0u || !slot.external_ctrl.release_tables)
                return false;
            return slot.external_ctrl.release_tables(slot.external_ctrl.context);
        }

        bool to_ept_mtype(mem_cache_type cache, unsigned &out) noexcept {
            switch (cache) {
                case mem_cache_type::wb: out = 6u; return true;
                case mem_cache_type::uc: out = 0u; return true;
                case mem_cache_type::wc: out = 1u; return true;
                case mem_cache_type::wt: out = 4u; return true;
                default: return false;
            }
        }

        hv_status to_hv_status(hv_ept_result r) noexcept {
            switch (r) {
                case HV_EPT_OK: return hv_status::ok;
                case HV_EPT_INVALID: return hv_status::invalid_arg;
                case HV_EPT_CONFLICT: return hv_status::busy;
                case HV_EPT_ABSENT: return hv_status::invalid_arg;
                case HV_EPT_RESOURCE: return hv_status::no_memory;
                default: return hv_status::hw_fault;
            }
        }

    }  // namespace

    hv_status ept::registry::init(const host_ops &ops, const hv_caps &caps, uint16_t space_id, uint64_t &root_pa,
                                uint64_t &root_token) noexcept {
        root_pa = 0;
        root_token = 0;
        if (!ops.pages.alloc_page || (!ops.pages.try_free_page && !ops.pages.free_page) || !ops.smp.broadcast_invept)
            return hv_status::invalid_arg;
        const unsigned phys_bits = caps.phys_addr_bits ? static_cast<unsigned>(caps.phys_addr_bits) : 48u;
        if (phys_bits < 32u || phys_bits > 52u)
            return hv_status::invalid_arg;

        ept_space_slot *slot = nullptr;
        {
            spin_guard lk(g_ept_table_lock);
            for (size_t i = 0; i < kMaxEptSpaces; ++i) {
                if (g_ept_spaces[i].state == ept_space_slot::kStateFree && g_ept_spaces[i].lookup_refs == 0u) {
                    slot = &g_ept_spaces[i];
                    *slot = {};
                    __atomic_store_n(&slot->state, ept_space_slot::kStateClaiming, __ATOMIC_RELEASE);
                    break;
                }
            }
        }
        if (!slot)
            return hv_status::no_memory;

        slot->space_id = space_id;
        slot->pages = ops.pages;
        slot->smp = ops.smp;
        ::new (static_cast<void *>(slot->ept_storage)) ept;

        const ept_caps ec{phys_bits, true, true, true, true};
        const hv_ept_pages pages{slot, slot_allocate_page, slot_map_page, slot_owns_page};
        const ept_control ctrl{slot, slot_quiescent, slot_invalidate, slot_detached, slot_release_tables};

        auto rollback_or_quarantine = [&]() noexcept -> bool {
            if (slot->ept_obj().close()) {
                slot->ept_obj().~ept();
                spin_guard lk(g_ept_table_lock);
                *slot = {};
                __atomic_store_n(&slot->state, ept_space_slot::kStateFree, __ATOMIC_RELEASE);
                return true;
            }
            uint64_t q_pa = slot->ept_obj().root_pa();
            if (q_pa == 0u) {
                for (size_t i = 0; i < slot->page_count; ++i) {
                    if (slot->table_pages[i].live && slot->table_pages[i].hpa != 0u) {
                        q_pa = slot->table_pages[i].hpa;
                        break;
                    }
                }
            }
            spin_guard lk(g_ept_table_lock);
            slot->ept_constructed = true;
            __atomic_store_n(&slot->root_token, UINT64_C(0), __ATOMIC_RELEASE);
            slot->root_pa = q_pa;
            __atomic_store_n(&slot->stage2_quarantined, true, __ATOMIC_RELEASE);
            __atomic_store_n(&slot->state, ept_space_slot::kStateQuarantined, __ATOMIC_RELEASE);
            root_pa = q_pa;
            root_token = 0u;
            return false;
        };

        if (!slot->ept_obj().initialize(ec, pages, ctrl)) {
            return rollback_or_quarantine() ? hv_status::no_memory : hv_status::hw_fault;
        }
        if (!slot->ept_obj().publish()) {
            rollback_or_quarantine();
            return hv_status::hw_fault;
        }

        const uint64_t tok = slot->ept_obj().eptp();
        const uint64_t pa = slot->ept_obj().root_pa();
        {
            spin_guard lk(g_ept_table_lock);
            slot->ept_constructed = true;
            __atomic_store_n(&slot->stage2_generation, 1u, __ATOMIC_RELEASE);
            mark_broadcast_synced(*slot);
            __atomic_store_n(&slot->stage2_quarantined, false, __ATOMIC_RELEASE);
            __atomic_store_n(&slot->root_token, tok, __ATOMIC_RELEASE);
            slot->root_pa = pa;
            __atomic_store_n(&slot->state, ept_space_slot::kStateActive, __ATOMIC_RELEASE);
        }
        root_pa = pa;
        root_token = tok;
        return hv_status::ok;
    }

    hv_status ept::registry::destroy(uint64_t root_pa) noexcept {
        if (root_pa == 0)
            return hv_status::invalid_arg;
        ept_space_slot *slot = nullptr;
        uint8_t prev_state = ept_space_slot::kStateActive;
        {
            spin_guard lk(g_ept_table_lock);
            for (size_t i = 0; i < kMaxEptSpaces; ++i) {
                auto &s = g_ept_spaces[i];
                if ((s.state == ept_space_slot::kStateActive || s.state == ept_space_slot::kStateQuarantined) &&
                    s.ept_constructed && s.root_pa == root_pa) {
                    if (s.external_backing)
                        return hv_status::invalid_state;
                    if (s.lookup_refs != 0u)
                        return hv_status::busy;
                    if (__atomic_load_n(&s.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                        __atomic_load_n(&s.bound_vcpus, __ATOMIC_ACQUIRE) != 0u || slot_running_vcpus(s) != 0u)
                        return hv_status::hw_fault;
                    prev_state = s.state;
                    __atomic_store_n(&s.state, ept_space_slot::kStateDestroying, __ATOMIC_RELEASE);
                    slot = &s;
                    break;
                }
            }
        }
        if (!slot)
            return hv_status::invalid_arg;
        auto restore_state = [&](uint8_t st) noexcept {
            spin_guard lk(g_ept_table_lock);
            __atomic_store_n(&slot->state, st, __ATOMIC_RELEASE);
        };
        ept_edit_guard guard(slot);
        if (!guard.acquired) {
            restore_state(prev_state);
            return hv_status::busy;
        }
        if (!slot->ept_obj().close()) {
            __atomic_store_n(&slot->stage2_quarantined, true, __ATOMIC_RELEASE);
            restore_state(ept_space_slot::kStateQuarantined);
            return hv_status::hw_fault;
        }
        slot->ept_obj().~ept();
        guard.slot = nullptr;
        spin_guard lk(g_ept_table_lock);
        *slot = {};
        __atomic_store_n(&slot->state, ept_space_slot::kStateFree, __ATOMIC_RELEASE);
        return hv_status::ok;
    }

    hv_status ept::registry::map(uint64_t root_pa, uint64_t gpa, uint64_t hpa, uint64_t size, mem_perm perm) noexcept {
        if (root_pa == 0 || size == 0 || (gpa & 0xfffu) || (hpa & 0xfffu) || (size & 0xfffu) ||
            gpa + size < gpa || hpa + size < hpa)
            return hv_status::invalid_arg;
        const unsigned perms = (perm.r ? 1u : 0u) | (perm.w ? 2u : 0u) | (perm.x ? 4u : 0u);
        unsigned mtype = 0;
        if (!(perms & 1u) || !to_ept_mtype(perm.cache, mtype))
            return hv_status::invalid_arg;
        auto ref = acquire_ept_slot_by_root(root_pa);
        if (!ref)
            return hv_status::invalid_arg;
        auto *slot = ref.get();
        ept_edit_guard guard(slot);
        if (!guard.acquired)
            return hv_status::busy;
        if (slot->ept_obj().failed())
            return hv_status::invalid_state;
        const auto r = slot->ept_obj().map(gpa, hpa, size, perms, mtype, true);
        if (r == HV_EPT_OK)
            __atomic_add_fetch(&slot->stage2_generation, 1u, __ATOMIC_ACQ_REL);
        return to_hv_status(r);
    }

    hv_status ept::registry::unmap(uint64_t root_pa, uint64_t gpa, uint64_t size) noexcept {
        if (root_pa == 0 || size == 0 || (gpa & 0xfffu) || (size & 0xfffu) || gpa + size < gpa)
            return hv_status::invalid_arg;
        auto ref = acquire_ept_slot_by_root(root_pa);
        if (!ref)
            return hv_status::invalid_arg;
        auto *slot = ref.get();
        ept_edit_guard guard(slot);
        if (!guard.acquired)
            return hv_status::busy;
        if (slot->ept_obj().failed())
            return hv_status::invalid_state;
        const auto r = slot->ept_obj().unmap(gpa, size);
        if (r == HV_EPT_OK)
            __atomic_add_fetch(&slot->stage2_generation, 1u, __ATOMIC_ACQ_REL);
        return to_hv_status(r);
    }

    hv_status ept::registry::protect(uint64_t root_pa, uint64_t gpa, uint64_t size, mem_perm perm) noexcept {
        if (root_pa == 0 || size == 0 || (gpa & 0xfffu) || (size & 0xfffu) || gpa + size < gpa)
            return hv_status::invalid_arg;
        const unsigned perms = (perm.r ? 1u : 0u) | (perm.w ? 2u : 0u) | (perm.x ? 4u : 0u);
        if (!(perms & 1u))
            return hv_status::invalid_arg;
        auto ref = acquire_ept_slot_by_root(root_pa);
        if (!ref)
            return hv_status::invalid_arg;
        auto *slot = ref.get();
        ept_edit_guard guard(slot);
        if (!guard.acquired)
            return hv_status::busy;
        if (slot->ept_obj().failed())
            return hv_status::invalid_state;
        const auto r = slot->ept_obj().protect(gpa, size, perms);
        if (r == HV_EPT_OK)
            __atomic_add_fetch(&slot->stage2_generation, 1u, __ATOMIC_ACQ_REL);
        return to_hv_status(r);
    }

    hv_status ept::registry::flush(uint16_t space_id, uint64_t root_token) noexcept {
        auto ref = acquire_ept_slot_by_token(space_id, root_token);
        if (!ref)
            return hv_status::invalid_arg;
        auto *slot = ref.get();
        ept_edit_guard guard(slot);
        if (!guard.acquired)
            return hv_status::busy;
        if (slot->ept_obj().failed())
            return hv_status::invalid_state;
        return slot->ept_obj().synchronize() ? hv_status::ok : hv_status::hw_fault;
    }

    hv_status ept::registry::managed_acquire(uint32_t &out_slot) noexcept {
        out_slot = UINT32_MAX;
        ept_space_slot *slot = nullptr;
        uint32_t idx = UINT32_MAX;
        {
            spin_guard lk(g_ept_table_lock);
            for (size_t i = 0; i < kMaxEptSpaces; ++i) {
                if (g_ept_spaces[i].state == ept_space_slot::kStateFree && g_ept_spaces[i].lookup_refs == 0u) {
                    slot = &g_ept_spaces[i];
                    *slot = {};
                    __atomic_store_n(&slot->state, ept_space_slot::kStateClaiming, __ATOMIC_RELEASE);
                    idx = static_cast<uint32_t>(i);
                    break;
                }
            }
        }
        if (!slot)
            return hv_status::no_memory;
        ::new (static_cast<void *>(slot->ept_storage)) ept;
        {
            spin_guard lk(g_ept_table_lock);
            slot->ept_constructed = true;
            slot->external_backing = true;
            __atomic_store_n(&slot->active_view_token, UINT64_C(0), __ATOMIC_RELEASE);
            __atomic_store_n(&slot->state, ept_space_slot::kStateActive, __ATOMIC_RELEASE);
        }
        out_slot = idx;
        return hv_status::ok;
    }

    hv_status ept::registry::managed_init(uint32_t slot_idx, unsigned phys_addr_bits,
                                        const stage2_table_ops &tables, const stage2_control_ops &ctrl,
                                        uint64_t &out_root_pa, uint64_t &out_root_token) noexcept {
        out_root_pa = 0;
        out_root_token = 0;
        auto ref = acquire_managed_ept_slot(slot_idx);
        if (!ref)
            return hv_status::invalid_state;
        auto &s = *ref.get();
        ept_edit_guard guard(&s);
        if (!guard.acquired || !s.ept_obj().closed() ||
            __atomic_load_n(&s.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
            __atomic_load_n(&s.bound_vcpus, __ATOMIC_ACQUIRE) != 0u)
            return hv_status::busy;
        if (phys_addr_bits < 32u || phys_addr_bits > 52u || !tables.allocate || !tables.map || !tables.owns ||
            !ctrl.quiescent || !ctrl.invalidate || !ctrl.detached || !ctrl.release_tables)
            return hv_status::invalid_arg;
        const stage2_table_ops prev_tables = s.external_tables;
        const stage2_control_ops prev_ctrl = s.external_ctrl_ops;
        s.external_tables = tables;
        s.external_ctrl_ops = ctrl;
        const ept_caps caps{phys_addr_bits, true, true, true, true};
        const hv_ept_pages wrapped_pages{&s, slot_external_alloc, slot_external_map, slot_external_owns};
        const ept_control wrapped_ctrl{&s, slot_external_ops_quiescent, slot_external_ops_invalidate,
                                       slot_external_ops_detached, slot_external_ops_release_tables};
        if (!s.ept_obj().initialize(caps, wrapped_pages, wrapped_ctrl)) {
            if (s.ept_obj().closed()) {
                s.external_tables = prev_tables;
                s.external_ctrl_ops = prev_ctrl;
            }
            return hv_status::hw_fault;
        }
        const uint64_t tok = s.ept_obj().eptp();
        const uint64_t pa = s.ept_obj().root_pa();
        {
            spin_guard lk(g_ept_table_lock);
            __atomic_store_n(&s.stage2_quarantined, false, __ATOMIC_RELEASE);
            __atomic_add_fetch(&s.stage2_generation, 1u, __ATOMIC_ACQ_REL);
            mark_broadcast_synced(s);
            __atomic_store_n(&s.root_token, tok, __ATOMIC_RELEASE);
            s.root_pa = pa;
        }
        out_root_pa = pa;
        out_root_token = tok;
        return hv_status::ok;
    }

    hv_status ept::registry::managed_borrow(uint32_t slot_idx, hv_mmu &out) noexcept {
        out = {};
        if (slot_idx >= kMaxEptSpaces)
            return hv_status::invalid_state;
        spin_guard lk(g_ept_table_lock);
        auto &s = g_ept_spaces[slot_idx];
        if (s.state != ept_space_slot::kStateActive || !s.ept_constructed || !s.external_backing)
            return hv_status::invalid_state;
        if (__atomic_load_n(&s.active_view_token, __ATOMIC_ACQUIRE) != 0u)
            return hv_status::busy;
        const uint64_t token = alloc_view_token();
        if (token == 0u)
            return hv_status::invalid_state;
        __atomic_store_n(&s.active_view_token, token, __ATOMIC_RELEASE);
        out = hv_mmu(&s, &g_stage2_borrowed_mmu_ops, &slot_view_valid, token);
        return hv_status::ok;
    }

    void ept::registry::managed_revoke(uint32_t slot_idx) noexcept {
        if (slot_idx >= kMaxEptSpaces)
            return;
        spin_guard lk(g_ept_table_lock);
        auto &s = g_ept_spaces[slot_idx];
        if (s.state != ept_space_slot::kStateFree && s.state != ept_space_slot::kStateClaiming &&
            s.external_backing)
            __atomic_store_n(&s.active_view_token, UINT64_C(0), __ATOMIC_RELEASE);
    }

    bool ept::registry::managed_can_edit(uint32_t slot_idx) noexcept {
        auto ref = acquire_managed_ept_slot(slot_idx);
        if (!ref)
            return false;
        auto &s = *ref.get();
        ept_edit_guard guard(&s);
        return guard.acquired && s.ept_obj().can_edit();
    }

    hv_mmu_rc ept::registry::managed_translate(uint32_t slot_idx, uint64_t gpa, hv_mmu_map &out) noexcept {
        auto ref = acquire_managed_ept_slot(slot_idx);
        if (!ref)
            return hv_mmu_rc::inval;
        const auto &s = *ref.get();
        hv_ept_mapping m{};
        const auto r = s.ept_obj().translate(gpa, m);
        if (r == HV_EPT_OK)
            out = {m.hpa, static_cast<uint8_t>(m.page_shift), static_cast<uint8_t>(m.permissions),
                   static_cast<uint8_t>(m.memory_type)};
        return to_mmu_rc(r);
    }

    uint64_t ept::registry::managed_root_token(uint32_t slot_idx) noexcept {
        auto ref = acquire_managed_ept_slot(slot_idx);
        if (!ref)
            return 0u;
        const auto &s = *ref.get();
        if (s.ept_obj().closed())
            return 0u;
        return __atomic_load_n(&s.root_token, __ATOMIC_ACQUIRE);
    }

    bool ept::registry::managed_accepts_vcpu(uint32_t slot_idx) noexcept {
        auto ref = acquire_managed_ept_slot(slot_idx);
        if (!ref)
            return false;
        const auto &s = *ref.get();
        if (__atomic_load_n(&s.root_token, __ATOMIC_ACQUIRE) == 0u ||
            __atomic_load_n(&s.stage2_quarantined, __ATOMIC_ACQUIRE))
            return false;
        const auto &ept = s.ept_obj();
        return !ept.closed() && !ept.closing() && !ept.failed();
    }

    uint32_t ept::registry::managed_generation(uint32_t slot_idx) noexcept {
        auto ref = acquire_managed_ept_slot(slot_idx);
        if (!ref)
            return 0u;
        return __atomic_load_n(&ref.get()->stage2_generation, __ATOMIC_ACQUIRE);
    }

    hv_status ept::registry::managed_close(uint32_t slot_idx) noexcept {
        if (slot_idx >= kMaxEptSpaces)
            return hv_status::invalid_state;
        return close_managed_ept_slot(g_ept_spaces[slot_idx]);
    }

    hv_status ept::registry::managed_release(uint32_t slot_idx) noexcept {
        if (slot_idx >= kMaxEptSpaces)
            return hv_status::invalid_state;
        ept_space_slot *slot = nullptr;
        {
            spin_guard lk(g_ept_table_lock);
            auto &s = g_ept_spaces[slot_idx];
            if (s.state == ept_space_slot::kStateFree)
                return hv_status::ok;
            if (s.state != ept_space_slot::kStateActive)
                return hv_status::busy;
            if (!s.external_backing)
                return hv_status::invalid_state;
            if (s.lookup_refs != 0u || __atomic_load_n(&s.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                __atomic_load_n(&s.bound_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                __atomic_load_n(&s.exec_state, __ATOMIC_ACQUIRE) != 0u ||
                __atomic_load_n(&s.active_view_token, __ATOMIC_ACQUIRE) != 0u || !s.ept_obj().closed())
                return hv_status::busy;
            __atomic_store_n(&s.state, ept_space_slot::kStateDestroying, __ATOMIC_RELEASE);
            slot = &s;
        }
        slot->ept_obj().~ept();
        spin_guard lk(g_ept_table_lock);
        *slot = {};
        __atomic_store_n(&slot->state, ept_space_slot::kStateFree, __ATOMIC_RELEASE);
        return hv_status::ok;
    }

    ept::managed_space::~managed_space() noexcept {
        if (_slot != kInvalidSlot)
            __builtin_trap();
    }

    hv_status ept::managed_space::acquire() noexcept {
        if (_slot != kInvalidSlot)
            return hv_status::busy;
        return ept::registry::managed_acquire(_slot);
    }

    hv_status ept::managed_space::borrow_mmu(hv_mmu &out) noexcept {
        return ept::registry::managed_borrow(_slot, out);
    }

    void ept::managed_space::revoke_mmu() noexcept {
        ept::registry::managed_revoke(_slot);
    }

    hv_status ept::managed_space::init(const ept_caps &caps, const hv_ept_pages &pages,
                                          const ept_control &ctrl, uint64_t &out_eptp) noexcept {
        out_eptp = 0;
        auto ref = acquire_managed_ept_slot(_slot);
        if (!ref)
            return hv_status::invalid_state;
        auto &s = *ref.get();
        ept_edit_guard guard(&s);
        if (!guard.acquired || !s.ept_obj().closed() ||
            __atomic_load_n(&s.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
            __atomic_load_n(&s.bound_vcpus, __ATOMIC_ACQUIRE) != 0u)
            return hv_status::busy;
        if (!pages.allocate || !pages.map || !pages.owns || !ctrl.quiescent || !ctrl.invalidate ||
            !ctrl.detached || !ctrl.release_tables)
            return hv_status::invalid_arg;
        const ept_control prev_ctrl = s.external_ctrl;
        s.external_ctrl = ctrl;
        const ept_control wrapped{&s, slot_external_quiescent, slot_external_invalidate, slot_external_detached,
                                  slot_external_release_tables};
        if (!s.ept_obj().initialize(caps, pages, wrapped)) {
            if (s.ept_obj().closed())
                s.external_ctrl = prev_ctrl;
            return hv_status::hw_fault;
        }
        const uint64_t tok = s.ept_obj().eptp();
        const uint64_t pa = s.ept_obj().root_pa();
        {
            spin_guard lk(g_ept_table_lock);
            __atomic_store_n(&s.stage2_quarantined, false, __ATOMIC_RELEASE);
            __atomic_add_fetch(&s.stage2_generation, 1u, __ATOMIC_ACQ_REL);
            mark_broadcast_synced(s);
            __atomic_store_n(&s.root_token, tok, __ATOMIC_RELEASE);
            s.root_pa = pa;
        }
        out_eptp = tok;
        return hv_status::ok;
    }

    bool ept::managed_space::can_edit() const noexcept {
        return ept::registry::managed_can_edit(_slot);
    }

    hv_mmu_rc ept::managed_space::translate(uint64_t gpa, hv_mmu_map &out) const noexcept {
        return ept::registry::managed_translate(_slot, gpa, out);
    }

    hv_status ept::managed_space::close() noexcept {
        return ept::registry::managed_close(_slot);
    }

    hv_status ept::managed_space::release() noexcept {
        if (_slot == kInvalidSlot)
            return hv_status::ok;
        const auto st = ept::registry::managed_release(_slot);
        if (st == hv_status::ok)
            _slot = kInvalidSlot;
        return st;
    }

    hv_status ept::cpu_link::attach(uint64_t root_token) noexcept {
        if (root_token == 0u || attached())
            return hv_status::invalid_state;
        spin_guard lk(g_ept_table_lock);
        for (size_t i = 0; i < kMaxEptSpaces; ++i) {
            auto &slot = g_ept_spaces[i];
            if (slot.state == ept_space_slot::kStateFree || slot.state == ept_space_slot::kStateClaiming)
                continue;
            if (slot.ept_constructed && slot.root_token == root_token) {
                if (slot.state != ept_space_slot::kStateActive || slot.ept_obj().closing() ||
                    slot.ept_obj().failed())
                    return hv_status::invalid_state;
                __atomic_add_fetch(&slot.attached_vcpus, 1u, __ATOMIC_ACQ_REL);
                _slot = static_cast<int32_t>(i);
                break;
            }
        }
        return hv_status::ok;
    }

    void ept::cpu_link::detach(uint64_t root_token) noexcept {
        if (auto *slot = tracked_ept_slot(_slot, root_token)) {
            if (__atomic_load_n(&slot->attached_vcpus, __ATOMIC_ACQUIRE) > 0u)
                __atomic_sub_fetch(&slot->attached_vcpus, 1u, __ATOMIC_ACQ_REL);
        }
        _slot = -1;
    }

    void ept::cpu_link::bind(uint64_t root_token) noexcept {
        if (auto *slot = tracked_ept_slot(_slot, root_token))
            __atomic_add_fetch(&slot->bound_vcpus, 1u, __ATOMIC_ACQ_REL);
    }

    void ept::cpu_link::unbind(uint64_t root_token) noexcept {
        if (auto *slot = tracked_ept_slot(_slot, root_token)) {
            if (__atomic_load_n(&slot->bound_vcpus, __ATOMIC_ACQUIRE) > 0u)
                __atomic_sub_fetch(&slot->bound_vcpus, 1u, __ATOMIC_ACQ_REL);
        }
    }

    hv_status ept::cpu_link::enter(uint64_t root_token, run_permit &out) const noexcept {
        if (attached() && !tracked_ept_slot(_slot, root_token))
            return hv_status::invalid_state;
        return out.acquire(_slot, root_token);
    }

    bool ept::cpu_link::ready(uint64_t root_token) const noexcept {
        if (!attached())
            return true;
        const auto *slot = tracked_ept_slot(_slot, root_token);
        return slot && __atomic_load_n(&slot->state, __ATOMIC_ACQUIRE) == ept_space_slot::kStateActive &&
               !__atomic_load_n(&slot->stage2_quarantined, __ATOMIC_ACQUIRE) && slot->ept_obj().ready();
    }

    bool ept::cpu_link::quarantined(uint64_t root_token) const noexcept {
        if (!attached())
            return false;
        const auto *slot = tracked_ept_slot(_slot, root_token);
        if (!slot)
            return true;
        return __atomic_load_n(&slot->state, __ATOMIC_ACQUIRE) != ept_space_slot::kStateActive ||
               __atomic_load_n(&slot->stage2_quarantined, __ATOMIC_ACQUIRE) ||
               slot->ept_obj().failed() || slot->ept_obj().closing();
    }

    uint32_t ept::cpu_link::stage2_generation(uint64_t root_token) const noexcept {
        if (!attached())
            return 0u;
        const auto *slot = tracked_ept_slot(_slot, root_token);
        return slot ? __atomic_load_n(&slot->stage2_generation, __ATOMIC_ACQUIRE) : 0u;
    }

    uint32_t ept::cpu_link::pcpu_synced_generation(uint64_t root_token, uint32_t pcpu_id) const noexcept {
        if (!attached() || pcpu_id >= kHvMaxPcpus)
            return 0u;
        const auto *slot = tracked_ept_slot(_slot, root_token);
        return slot ? __atomic_load_n(&slot->synced_generation[pcpu_id], __ATOMIC_ACQUIRE) : 0u;
    }

    void ept::cpu_link::mark_pcpu_synced(uint64_t root_token, uint32_t pcpu_id, uint32_t gen) const noexcept {
        if (!attached() || pcpu_id >= kHvMaxPcpus)
            return;
        if (auto *slot = tracked_ept_slot(_slot, root_token))
            __atomic_store_n(&slot->synced_generation[pcpu_id], gen, __ATOMIC_RELEASE);
    }

    hv_status ept::run_permit::acquire(int32_t idx, uint64_t root_token) noexcept {
        if (_admitted || root_token == 0u || idx < -1 || idx >= static_cast<int32_t>(kMaxEptSpaces))
            return hv_status::invalid_state;
        if (idx >= 0) {
            auto &slot = g_ept_spaces[static_cast<size_t>(idx)];
            uint32_t cur = __atomic_load_n(&slot.exec_state, __ATOMIC_ACQUIRE);
            for (;;) {
                if ((cur & ept_space_slot::kExecEditBit) != 0u ||
                    cur >= (ept_space_slot::kExecEditBit - 1u))
                    return hv_status::busy;
                if (__atomic_compare_exchange_n(&slot.exec_state, &cur, cur + 1u, false,
                                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                    break;
            }
        }
        _root_token = root_token;
        _slot = idx;
        _admitted = true;
        return hv_status::ok;
    }

    bool ept::run_permit::ready() const noexcept {
        if (!_admitted)
            return false;
        if (_slot < 0)
            return true;  // Caller-supplied legacy EPTP has no attachment.
        const auto &slot = g_ept_spaces[static_cast<size_t>(_slot)];
        return __atomic_load_n(&slot.state, __ATOMIC_ACQUIRE) == ept_space_slot::kStateActive &&
               !__atomic_load_n(&slot.stage2_quarantined, __ATOMIC_ACQUIRE) &&
               slot.ept_obj().ready();
    }

    bool ept::run_permit::quarantined() const noexcept {
        if (!_admitted)
            return true;
        if (_slot < 0)
            return false;
        const auto &slot = g_ept_spaces[static_cast<size_t>(_slot)];
        return __atomic_load_n(&slot.state, __ATOMIC_ACQUIRE) != ept_space_slot::kStateActive ||
               __atomic_load_n(&slot.stage2_quarantined, __ATOMIC_ACQUIRE) ||
               slot.ept_obj().failed() || slot.ept_obj().closing();
    }

    uint32_t ept::run_permit::stage2_generation() const noexcept {
        if (!_admitted || _slot < 0)
            return 0u;
        return __atomic_load_n(&g_ept_spaces[static_cast<size_t>(_slot)].stage2_generation, __ATOMIC_ACQUIRE);
    }

    uint32_t ept::run_permit::pcpu_synced_generation(uint32_t pcpu_id) const noexcept {
        if (!_admitted || _slot < 0 || pcpu_id >= kHvMaxPcpus)
            return 0u;
        return __atomic_load_n(&g_ept_spaces[static_cast<size_t>(_slot)].synced_generation[pcpu_id], __ATOMIC_ACQUIRE);
    }

    void ept::run_permit::mark_pcpu_synced(uint32_t pcpu_id, uint32_t gen) const noexcept {
        if (!_admitted || _slot < 0 || pcpu_id >= kHvMaxPcpus)
            return;
        __atomic_store_n(&g_ept_spaces[static_cast<size_t>(_slot)].synced_generation[pcpu_id], gen, __ATOMIC_RELEASE);
    }

    void ept::run_permit::release() noexcept {
        if (_admitted && _slot >= 0)
            __atomic_sub_fetch(&g_ept_spaces[static_cast<size_t>(_slot)].exec_state, 1u, __ATOMIC_ACQ_REL);
        _root_token = 0u;
        _slot = -1;
        _admitted = false;
    }

    bool ept::read_view::acquire(const run_permit &turn) noexcept {
        if (!turn._admitted || _access._admitted)
            return false;
        const uint64_t root_pa = turn._root_token & ~UINT64_C(0xfff);
        if (turn._slot >= 0) {
            const auto &slot = g_ept_spaces[static_cast<size_t>(turn._slot)];
            // An attached turn already excludes edits and teardown. Only the
            // root admitted for that vCPU is eligible; do not scan for a peer.
            return slot.ept_obj().root_pa() == root_pa &&
                   _access.acquire(turn._slot, turn._root_token) == hv_status::ok;
        }
        // Preserve the legacy lookup by physical root for an untracked EPTP.
        // Keep its existing registry pin and edit exclusion for the whole walk.
        auto ref = acquire_ept_slot_by_root(root_pa);
        if (!ref)
            return false;
        const auto idx = static_cast<int32_t>(ref.get() - g_ept_spaces);
        if (_access.acquire(idx, turn._root_token) != hv_status::ok)
            return false;
        _lookup_slot = idx;
        ref.slot = nullptr; // This view releases the lookup reference.
        return true;
    }

    ept::read_view::~read_view() noexcept {
        _access.release();
        if (_lookup_slot >= 0) {
            ept_slot_ref ref(&g_ept_spaces[static_cast<size_t>(_lookup_slot)]);
        }
    }

    bool ept::read_view::resolve(void *raw, uint64_t page_gpa, uint8_t, uint64_t *page_hpa,
                                 const uint64_t **page_pointer, uint8_t *perm01) noexcept {
        const auto *view = static_cast<const read_view *>(raw);
        if (!view || !view->_access._admitted || view->_access._slot < 0 || (page_gpa & 4095u) != 0u)
            return false;
        const auto &slot = g_ept_spaces[static_cast<size_t>(view->_access._slot)];
        hv_ept_mapping mapping{};
        // The nested walker only admits write-back RAM, including its table pages.
        if (slot.ept_obj().translate(page_gpa, mapping) != HV_EPT_OK || mapping.memory_type != 6u)
            return false;
        const uint64_t hpa = mapping.hpa & ~UINT64_C(4095);
        if (page_hpa)
            *page_hpa = hpa;
        if (perm01)
            *perm01 = static_cast<uint8_t>(mapping.permissions) & 7u;
        if (page_pointer) {
            if (!slot.external_tables.map)
                return false;
            *page_pointer = slot.external_tables.map(slot.external_tables.ctx, hpa);
            if (!*page_pointer)
                return false;
        }
        return true;
    }

}  // namespace syle::vmx
