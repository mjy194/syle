#include "quota.hpp"

namespace vmm {

    bool quota::bind_backend(const mem_backend_ops &ops, void *ctx) noexcept {
        if (_busy || !ops.alloc || !ops.try_free)
            return false;
        for (const auto &s : _spaces)
            if (s.epoch)
                return false;
        for (size_t i = 0; i < kMaxGrants; ++i) {
            if (_slots[i].state != slot_state::empty)
                return false;
        }
        _ops = ops;
        _ctx = ctx;
        return true;
    }

    bool quota::set_global_budget(uint64_t limit_bytes) noexcept {
        if (_busy)
            return false;
        if (limit_bytes != 0 && ((limit_bytes & (kPageSize - 1u)) != 0 || limit_bytes < used_bytes(0)))
            return false;
        _global_budget = limit_bytes;
        return true;
    }

    bool quota::set_vm_budget(uint64_t vm_id, uint64_t limit_bytes) noexcept {
        if (_busy || !vm_id)
            return false;
        if (limit_bytes != 0 && ((limit_bytes & (kPageSize - 1u)) != 0 || limit_bytes < used_bytes(vm_id)))
            return false;
        vm_budget_entry *free_slot = nullptr;
        for (auto &entry : _vm_budgets) {
            if (entry.vm_id == vm_id) {
                if (limit_bytes == 0)
                    entry = {};
                else
                    entry.limit_bytes = limit_bytes;
                return true;
            }
            if (!entry.vm_id && !free_slot)
                free_slot = &entry;
        }
        if (limit_bytes == 0)
            return true;
        if (!free_slot)
            return false;
        *free_slot = {vm_id, limit_bytes};
        return true;
    }

    uint64_t quota::vm_budget_limit(uint64_t vm_id) const noexcept {
        if (!vm_id)
            return 0;
        for (const auto &entry : _vm_budgets) {
            if (entry.vm_id == vm_id)
                return entry.limit_bytes;
        }
        return 0;
    }

    uint64_t quota::active_bytes(uint64_t vm_id) const noexcept {
        uint64_t total = 0;
        for (size_t i = 0; i < kMaxGrants; ++i) {
            const auto &s = _slots[i];
            if (s.state == slot_state::active && (vm_id == 0 || s.vm_id == vm_id))
                total += s.ext.size;
        }
        return total;
    }

    uint64_t quota::retained_bytes(uint64_t vm_id) const noexcept {
        uint64_t total = 0;
        for (size_t i = 0; i < kMaxGrants; ++i) {
            const auto &s = _slots[i];
            if ((s.state == slot_state::quarantine_pending || s.state == slot_state::quarantine_locked) &&
                (vm_id == 0 || s.vm_id == vm_id))
                total += s.ext.size;
        }
        return total;
    }

    bool quota::can_allocate(uint64_t vm_id, uint64_t sz) const noexcept {
        if (!vm_id || !sz || (sz & (kPageSize - 1u)) != 0)
            return false;
        const uint64_t total_used = used_bytes(0);
        if (sz > UINT64_MAX - total_used)
            return false;
        if (_global_budget != 0 && total_used + sz > _global_budget)
            return false;
        const uint64_t vm_limit = vm_budget_limit(vm_id);
        if (vm_limit != 0) {
            const uint64_t vm_used = used_bytes(vm_id);
            if (sz > UINT64_MAX - vm_used || vm_used + sz > vm_limit)
                return false;
        }
        return true;
    }

    bool quota::alloc(uint64_t vm_id, uint64_t sz, uint32_t flags, mem_grant &out) noexcept {
        if (_busy || !_ops.alloc || !vm_id || !sz || (sz & (kPageSize - 1u)) != 0 || _next_id == 0)
            return false;
        if (!can_allocate(vm_id, sz))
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
        syle::hv_phys_ext ext{};
        const bool ok = _ops.alloc(_ctx, vm_id, sz, flags, ext);
        _busy = false;
        if (!ok || !ext.size || ext.size < sz || (ext.size & (kPageSize - 1u)) != 0)
            return false;
        if (!ext.pages && (!ext.hpa || (ext.hpa & (kPageSize - 1u)) != 0 || ext.hpa > UINT64_MAX - (ext.size - 1u)))
            return false;
        // 后端返回的物理区间可能大于请求值，若超出配额则 fail-closed 回滚或隔离。
        if (!can_allocate(vm_id, ext.size)) {
            _busy = true;
            const free_rc rc = _ops.try_free ? _ops.try_free(_ctx, vm_id, ext) : free_rc::locked;
            _busy = false;
            if (rc != free_rc::ok) {
                const uint64_t id = _next_id++;
                const slot_state st = (rc == free_rc::locked) ? slot_state::quarantine_locked
                                                              : slot_state::quarantine_pending;
                _slots[free_idx] = {st, vm_id, id, ext};
            }
            return false;
        }

        const uint64_t id = _next_id++;
        _slots[free_idx] = {slot_state::active, vm_id, id, ext};
        out = {id, ext};
        return true;
    }

    bool quota::try_free(uint64_t vm_id, mem_grant &g) noexcept {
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
            if (w.grant == &_slots[idx])
                return false;

        _busy = true;
        const free_rc rc = _ops.try_free(_ctx, vm_id, _slots[idx].ext);
        _busy = false;

        g = {};
        if (rc == free_rc::ok) {
            _slots[idx] = {};
            return true;
        }
        _slots[idx].state = (rc == free_rc::locked) ? slot_state::quarantine_locked : slot_state::quarantine_pending;
        return false;
    }

    syle::domain::mapping_policy quota::policy(uint64_t vm_id) noexcept {
        return {this, vm_id, bind_space, allows, release_space};
    }

    uint64_t quota::bind_space(void *ctx, uint64_t owner) noexcept {
        auto &m = *static_cast<quota *>(ctx);
        if (m._busy || !owner || !m._next_epoch)
            return 0;
        space *free = nullptr;
        for (auto &s : m._spaces) {
            if (s.owner == owner)
                return 0;
            if (!s.epoch && !free)
                free = &s;
        }
        if (!free)
            return 0;
        *free = {owner, m._next_epoch++};
        return free->epoch;
    }

    void quota::release_space(void *ctx, uint64_t epoch) noexcept {
        auto &m = *static_cast<quota *>(ctx);
        for (auto &s : m._spaces) {
            if (!epoch || s.epoch != epoch)
                continue;
            for (auto &w : m._windows)
                if (w.epoch == epoch)
                    w = {};
            s = {};
            return;
        }
        __builtin_trap();
    }

    bool quota::authorize(uint64_t owner, const mem_grant &g, uint64_t gpa,
                          uint8_t permissions, uint8_t cache) noexcept {
        return issue(owner, g, owner, gpa, permissions, cache);
    }

    bool quota::revoke_window(uint64_t owner, const mem_grant &g, uint64_t gpa) noexcept {
        if (_busy || !owner || !g.id || (gpa & (kPageSize - 1u)))
            return false;
        const grant_slot *slot = nullptr;
        for (const auto &s : _slots)
            if (s.state == slot_state::active && s.id == g.id && s.vm_id == owner)
                slot = &s;
        if (!slot || slot->ext.hpa != g.ext.hpa || slot->ext.pages != g.ext.pages ||
            slot->ext.size != g.ext.size)
            return false;
        uint64_t source = 0;
        for (const auto &s : _spaces) {
            if (s.owner == owner) {
                source = s.epoch;
                break;
            }
        }
        if (!source)
            return false;
        window *target = nullptr;
        for (auto &w : _windows) {
            if (w.grant != slot)
                continue;
            // Fail-closed：存在任何跨 VM 共享接收方窗口或非目标窗口引用同一 grant 时拒绝撤销。
            if (w.epoch != source || w.gpa != gpa)
                return false;
            target = &w;
        }
        if (!target)
            return false;
        *target = {};
        return true;
    }

    bool quota::share(uint64_t owner, const mem_grant &g, uint64_t recipient,
                      uint64_t gpa, uint8_t permissions) noexcept {
        if (recipient == owner)
            return false;
        return issue(owner, g, recipient, gpa, permissions, 0);
    }

    bool quota::issue(uint64_t owner, const mem_grant &g, uint64_t recipient, uint64_t gpa,
                      uint8_t permissions, uint8_t cache) noexcept {
        if (_busy || !g.id || !owner || !recipient || (gpa & 4095u) || !(permissions & 1u) ||
            (permissions & ~7u) || (cache != 0 && cache != 6))
            return false;
        const grant_slot *slot = nullptr;
        for (const auto &s : _slots)
            if (s.state == slot_state::active && s.id == g.id && s.vm_id == owner)
                slot = &s;
        if (!slot || slot->ext.hpa != g.ext.hpa || slot->ext.pages != g.ext.pages ||
            slot->ext.size != g.ext.size || gpa >= (UINT64_C(1) << 48) ||
            g.ext.size > (UINT64_C(1) << 48) - gpa)
            return false;
        uint64_t target = 0, source = 0;
        for (const auto &s : _spaces) {
            if (s.owner == recipient)
                target = s.epoch;
            if (s.owner == owner)
                source = s.epoch;
        }
        if (!target || !source)
            return false;
        window *free = nullptr;
        bool permitted = owner == recipient;
        for (auto &w : _windows) {
            if (!w.grant) {
                if (!free)
                    free = &w;
                continue;
            }
            if (w.epoch == target && gpa < w.gpa + w.grant->ext.size && w.gpa < gpa + g.ext.size)
                return false;
            if (w.grant != slot)
                continue;
            // 每笔 grant 仅有单一属主窗口；跨 VM 共享窗口仅允许收敛权限。
            if (w.epoch == target || owner == recipient)
                return false;
            if (w.epoch == source && !(permissions & ~w.permissions)) {
                permitted = true;
                cache = w.cache;
            }
        }
        if (!free || !permitted)
            return false;
        *free = {slot, target, gpa, permissions, cache};
        return true;
    }

    bool quota::allows_const(const quota *self, uint64_t epoch, uint64_t gpa, uint64_t hpa, uint64_t size,
                             uint8_t perm, uint8_t cache) noexcept {
        if (!self || !epoch || !size || !perm || !hpa || ((gpa | hpa | size) & 4095u) ||
            size > UINT64_MAX - hpa)
            return false;
        for (const auto &w : self->_windows) {
            if (w.epoch != epoch || gpa < w.gpa)
                continue;
            const auto &ext = w.grant->ext;
            const auto offset = gpa - w.gpa;
            if (offset >= ext.size)
                continue;
            if (size > ext.size - offset || (perm & ~w.permissions) || cache != w.cache)
                return false;
            if (!ext.pages)
                return hpa == ext.hpa + offset;
            for (uint64_t i = 0; i < size; i += kPageSize)
                if (ext.pages[(offset + i) / kPageSize] != hpa + i)
                    return false;
            return true;
        }
        return false;
    }

    bool quota::allows(void *ctx, uint64_t epoch, uint64_t gpa, uint64_t hpa, uint64_t size,
                       uint8_t perm, uint8_t cache) noexcept {
        return allows_const(static_cast<const quota *>(ctx), epoch, gpa, hpa, size, perm, cache);
    }

}  // namespace vmm
