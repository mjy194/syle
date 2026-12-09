#include "memmgr.hpp"

namespace syle {

    bool memmgr::bind_backend(const mem_backend_ops &ops, void *ctx) noexcept {
        if (_busy || !ops.alloc || !ops.try_free)
            return false;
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
        hv::phys_ext ext{};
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
        if (idx == kMaxGrants)
            return false;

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

}  // namespace syle
