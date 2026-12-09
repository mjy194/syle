#include "devmgr.hpp"

namespace syle {

    bool devmgr::bind_backend(const dev_backend_ops &ops, void *ctx) noexcept {
        if (_busy || !ops.assign || !ops.try_revoke)
            return false;
        for (size_t i = 0; i < _count; ++i) {
            if (_devs[i].state != dev_state::available)
                return false;
        }
        _ops = ops;
        _ctx = ctx;
        return true;
    }

    bool devmgr::reg(const dev_desc *devs, unsigned cnt) noexcept {
        if (_busy || !devs || !cnt || cnt > kMaxDevs - _count)
            return false;
        // Validate all entries before mutating (atomic all-or-nothing).
        for (unsigned i = 0; i < cnt; ++i) {
            for (size_t j = 0; j < _count; ++j) {
                if (_devs[j].desc.bdf == devs[i].bdf)
                    return false;
            }
            for (unsigned k = 0; k < i; ++k) {
                if (devs[k].bdf == devs[i].bdf)
                    return false;
            }
        }
        for (unsigned i = 0; i < cnt; ++i) {
            _devs[_count++] = {devs[i], dev_state::available, 0, 0, 0};
        }
        return true;
    }

    bool devmgr::assign(uint64_t vm_id, uint16_t bdf, pt_grant &out) noexcept {
        if (_busy || !_ops.assign || !vm_id)
            return false;
        size_t idx = kMaxDevs;
        uint32_t used_slots = 0;
        for (size_t i = 0; i < _count; ++i) {
            if (_devs[i].desc.bdf == bdf)
                idx = i;
            if (_devs[i].vm_id == vm_id && _devs[i].state != dev_state::available && _devs[i].gslot < kMaxGuestSlots)
                used_slots |= (UINT32_C(1) << _devs[i].gslot);
        }
        if (idx == kMaxDevs)
            return false;
        auto &d = _devs[idx];
        if (d.state != dev_state::available)
            return false;
        // Internal VMM policy: never pass through host-reserved or boot-critical devices.
        if (d.desc.flags & (dev_desc::kFlagHostReserved | dev_desc::kFlagBoot))
            return false;

        uint8_t gslot = kMaxGuestSlots;
        for (uint8_t s = 0; s < kMaxGuestSlots; ++s) {
            if ((used_slots & (UINT32_C(1) << s)) == 0) {
                gslot = s;
                break;
            }
        }
        if (gslot == kMaxGuestSlots)
            return false;

        _busy = true;
        uint16_t irqs = 0;
        const bool ok = _ops.assign(_ctx, bdf, gslot, irqs);
        _busy = false;
        if (!ok)
            return false;

        d.state = dev_state::assigned;
        d.vm_id = vm_id;
        d.gslot = gslot;
        d.irqs = irqs;
        out = {bdf, gslot, irqs};
        return true;
    }

    bool devmgr::try_revoke(uint64_t vm_id, pt_grant &g) noexcept {
        if (_busy || !_ops.try_revoke || !vm_id)
            return false;
        size_t idx = kMaxDevs;
        for (size_t i = 0; i < _count; ++i) {
            if (_devs[i].state == dev_state::assigned && _devs[i].vm_id == vm_id && _devs[i].desc.bdf == g.bdf &&
                _devs[i].gslot == g.gslot) {
                idx = i;
                break;
            }
        }
        if (idx == kMaxDevs)
            return false;

        _busy = true;
        const free_rc rc = _ops.try_revoke(_ctx, g.bdf, g.gslot);
        _busy = false;

        g = {};
        if (rc == free_rc::ok) {
            _devs[idx].state = dev_state::available;
            _devs[idx].vm_id = 0;
            _devs[idx].gslot = 0;
            _devs[idx].irqs = 0;
            return true;
        }
        _devs[idx].state =
            (rc == free_rc::locked) ? dev_state::quarantine_locked : dev_state::quarantine_pending;
        return false;
    }

}  // namespace syle
