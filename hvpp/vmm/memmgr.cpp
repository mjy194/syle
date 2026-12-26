#include "memmgr.hpp"

namespace syle {

    bool memmgr::bind_backend(const mem_backend_ops &ops, void *ctx) noexcept {
        if (_busy || !ops.alloc || !ops.try_free)
            return false;
        for (const auto &s : _spaces)
            if (s.epoch) return false;
        for (size_t i = 0; i < kMaxGrants; ++i) {
            if (_slots[i].state != slot_state::empty)
                return false;
        }
        _ops = ops;
        _ctx = ctx;
        return true;
    }

    bool memmgr::alloc(uint64_t vm_id, uint64_t sz, uint32_t flags, mem_grant &out) noexcept {
        if (_busy || !_ops.alloc || !vm_id || !sz || (sz & (kPageSize - 1u)) != 0 || _next_id == 0)
            return false;
        size_t free_idx = kMaxGrants;
        for (size_t i = 0; i < kMaxGrants; ++i) {
            if (_slots[i].state == slot_state::empty) {
                free_idx = i;
                break;
            }
        }
        if (free_idx == kMaxGrants)
            return false;

        _busy = true;
        hv_phys_ext ext{};
        const bool ok = _ops.alloc(_ctx, sz, flags, ext);
        _busy = false;
        if (!ok || !ext.size || ext.size < sz || (ext.size & (kPageSize - 1u)) != 0)
            return false;
        if (!ext.pages && (!ext.hpa || (ext.hpa & (kPageSize - 1u)) != 0 || ext.hpa > UINT64_MAX - (ext.size - 1u)))
            return false;

        const uint64_t id = _next_id++;
        _slots[free_idx] = {slot_state::active, vm_id, id, ext};
        out = {id, ext};
        return true;
    }

    bool memmgr::try_free(uint64_t vm_id, mem_grant &g) noexcept {
        if (_busy || !_ops.try_free || !vm_id || !g.id)
            return false;
        size_t idx = kMaxGrants;
        for (size_t i = 0; i < kMaxGrants; ++i) {
            if (_slots[i].state == slot_state::active && _slots[i].vm_id == vm_id && _slots[i].id == g.id) {
                idx = i;
                break;
            }
        }
        if (idx == kMaxGrants || g.ext.hpa != _slots[idx].ext.hpa || g.ext.pages != _slots[idx].ext.pages ||
            g.ext.size != _slots[idx].ext.size)
            return false;
        for (const auto &w : _windows)
            if (w.grant == &_slots[idx]) return false;

        _busy = true;
        const free_rc rc = _ops.try_free(_ctx, _slots[idx].ext);
        _busy = false;

        g = {};
        if (rc == free_rc::ok) {
            _slots[idx] = {};
            return true;
        }
        _slots[idx].state = (rc == free_rc::locked) ? slot_state::quarantine_locked : slot_state::quarantine_pending;
        return false;
    }

    domain::mapping_policy memmgr::policy(uint64_t vm_id) noexcept {
        return {this, vm_id, bind_space, allows, release_space};
    }

    uint64_t memmgr::bind_space(void *ctx, uint64_t owner) noexcept {
        auto &m = *static_cast<memmgr *>(ctx);
        if (m._busy || !owner || !m._next_epoch) return 0;
        space *free = nullptr;
        for (auto &s : m._spaces) {
            if (s.owner == owner) return 0;
            if (!s.epoch && !free) free = &s;
        }
        if (!free) return 0;
        *free = {owner, m._next_epoch++};
        return free->epoch;
    }

    void memmgr::release_space(void *ctx, uint64_t epoch) noexcept {
        auto &m = *static_cast<memmgr *>(ctx);
        for (auto &s : m._spaces) {
            if (!epoch || s.epoch != epoch) continue;
            for (auto &w : m._windows)
                if (w.epoch == epoch) w = {};
            s = {};
            return;
        }
        __builtin_trap();
    }

    bool memmgr::authorize(uint64_t owner, const mem_grant &g, uint64_t gpa,
                           uint8_t permissions, uint8_t cache) noexcept {
        return issue(owner, g, owner, gpa, permissions, cache);
    }

    bool memmgr::share(uint64_t owner, const mem_grant &g, uint64_t recipient,
                       uint64_t gpa, uint8_t permissions) noexcept {
        if (recipient == owner) return false;
        return issue(owner, g, recipient, gpa, permissions, 0);
    }

    bool memmgr::issue(uint64_t owner, const mem_grant &g, uint64_t recipient, uint64_t gpa,
                       uint8_t permissions, uint8_t cache) noexcept {
        if (_busy || !g.id || !owner || !recipient || (gpa & 4095) || !(permissions & 1) ||
            (permissions & ~7u) || (cache != 0 && cache != 6)) return false;
        const grant_slot *slot = nullptr;
        for (const auto &s : _slots)
            if (s.state == slot_state::active && s.id == g.id && s.vm_id == owner) slot = &s;
        if (!slot || slot->ext.hpa != g.ext.hpa || slot->ext.pages != g.ext.pages ||
            slot->ext.size != g.ext.size || gpa >= (UINT64_C(1) << 48) ||
            g.ext.size > (UINT64_C(1) << 48) - gpa) return false;
        uint64_t target = 0, source = 0;
        for (const auto &s : _spaces) {
            if (s.owner == recipient) target = s.epoch;
            if (s.owner == owner) source = s.epoch;
        }
        if (!target || !source) return false;
        window *free = nullptr;
        bool permitted = owner == recipient;
        for (auto &w : _windows) {
            if (!w.grant) {
                if (!free) free = &w;
                continue;
            }
            if (w.epoch == target && gpa < w.gpa + w.grant->ext.size && w.gpa < gpa + g.ext.size)
                return false;
            if (w.grant != slot) continue;
            // A grant has one owning window. A shared window can only narrow it.
            if (w.epoch == target || owner == recipient) return false;
            if (w.epoch == source && !(permissions & ~w.permissions)) {
                permitted = true;
                cache = w.cache;
            }
        }
        if (!free || !permitted) return false;
        *free = {slot, target, gpa, permissions, cache};
        return true;
    }

    bool memmgr::allows(void *ctx, uint64_t epoch, uint64_t gpa, uint64_t hpa, uint64_t size,
                        uint8_t perm, uint8_t cache) noexcept {
        const auto &m = *static_cast<const memmgr *>(ctx);
        if (!epoch || !size || !perm || !hpa || ((gpa | hpa | size) & 4095) ||
            size > UINT64_MAX - hpa) return false;
        for (const auto &w : m._windows) {
            if (w.epoch != epoch || gpa < w.gpa) continue;
            const auto &ext = w.grant->ext;
            const auto offset = gpa - w.gpa;
            if (offset >= ext.size) continue;
            if (size > ext.size - offset || (perm & ~w.permissions) || cache != w.cache) return false;
            if (!ext.pages) return hpa == ext.hpa + offset;
            for (uint64_t i = 0; i < size; i += kPageSize)
                if (ext.pages[(offset + i) / kPageSize] != hpa + i) return false;
            return true;
        }
        return false;
    }
}  // namespace syle
