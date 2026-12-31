#include "slat.hpp"

#include <hv/hv.hpp>
#include <hv/vp.hpp>
#include <new>
#include "backend/hv_backend.hpp"
#include "../support/aperture_gate.hpp"

namespace syle {

    hv_mmu domain::slat_view::raw() const noexcept {
        return hv_mmu(_ctx, _ops, _valid, _token);
    }

    bool domain::slat_view::bound() const noexcept {
        return raw().bound();
    }

    hv_mmu_rc domain::slat_view::map(uint64_t gpa, uint64_t hpa, uint64_t sz, uint8_t perm, uint8_t mtype, bool large) noexcept {
        if (!bound()) return hv_mmu_rc::inval;
        if (!authorized(gpa, hpa, sz, perm, mtype)) return hv_mmu_rc::denied;
        return raw().map(gpa, hpa, sz, perm, mtype, large);
    }

    hv_mmu_rc domain::slat_view::check_edit(uint64_t gpa, uint64_t size, uint8_t value, bool cache) const noexcept {
        if (!_mapping_owner) return hv_mmu_rc::ok;
        if (!size || ((gpa | size) & 4095u) || size > UINT64_MAX - gpa) return hv_mmu_rc::inval;
        // Validate every leaf before mutating the first one. A region can be
        // backed by non-contiguous pages with different cache attributes.
        for (uint64_t off = 0; off < size; off += 4096) {
            hv_mmu_map current{};
            const auto rc = xlate(gpa + off, current);
            if (rc != hv_mmu_rc::ok) return rc;
            if (!authorized(gpa + off, current.hpa, 4096, cache ? current.perm : value,
                            cache ? value : current.mtype)) return hv_mmu_rc::denied;
        }
        return hv_mmu_rc::ok;
    }

    hv_mmu_rc domain::slat_view::unmap(uint64_t gpa, uint64_t sz) noexcept {
        return raw().unmap(gpa, sz);
    }

    hv_mmu_rc domain::slat_view::prot(uint64_t gpa, uint64_t sz, uint8_t perm) noexcept {
        const auto rc = check_edit(gpa, sz, perm, false);
        if (rc != hv_mmu_rc::ok) return rc;
        return raw().prot(gpa, sz, perm);
    }

    hv_mmu_rc domain::slat_view::retype(uint64_t gpa, uint64_t sz, uint8_t mtype) noexcept {
        const auto rc = check_edit(gpa, sz, mtype, true);
        if (rc != hv_mmu_rc::ok) return rc;
        return raw().retype(gpa, sz, mtype);
    }

    hv_mmu_rc domain::slat_view::xlate(uint64_t gpa, hv_mmu_map &out) const noexcept {
        return raw().xlate(gpa, out);
    }

    bool domain::slat_view::can_edit() noexcept {
        return raw().can_edit();
    }

    bool domain::slat_view::sync() noexcept {
        return raw().sync();
    }

    bool domain::slat_view::pub() noexcept {
        return raw().pub();
    }

    bool domain::slat_view::try_close() noexcept {
        return raw().try_close();
    }

    bool domain::slat_view::ready() const noexcept {
        return raw().ready();
    }

    bool domain::slat_view::failed() const noexcept {
        return raw().failed();
    }

    bool domain::slat_view::closed() const noexcept {
        return raw().closed();
    }

    bool domain::slat::bound_to(const hv &host) const noexcept {
        return valid() && host.is_ready() &&
               _owner_id == reinterpret_cast<uintptr_t>(&host) && _owner_epoch != 0 &&
               _owner_epoch == host.backend_epoch();
    }
    domain::slat::~slat() noexcept {
        if (!closed())
            __builtin_trap();
    }

    hv_status domain::slat::init(hv &host, uint16_t space_id) noexcept {
        if (_managed_slot != kInvalidManagedSlot || _root_pa != 0 || _owner_id != 0 || _stage2_quarantined)
            return hv_status::invalid_state;
        const uint64_t epoch = host.backend_epoch();
        if (!host.is_ready() || epoch == 0)
            return hv_status::invalid_state;
        const auto &mmu = host.mmu_dispatch();
        if (!mmu.init)
            return hv_status::unsupported;
        if (!host.acquire_stage2_root())
            return hv_status::no_memory;
        uint64_t root_pa = 0;
        uint64_t root_token = 0;
        const auto st = mmu.init(host.host(), host.caps(), space_id, root_pa, root_token);
        if (st != hv_status::ok) {
            if (root_pa != 0) {
                // Backend rollback failed and quarantined the slot under recovery handle root_pa.
                // Retain ownership in quarantined state so caller must drain via destroy(host).
                _stage2 = {mmu.destroy, mmu.map, mmu.unmap, mmu.protect, mmu.flush};
                _owner_id = reinterpret_cast<uintptr_t>(&host);
                _owner_epoch = epoch;
                _root_pa = root_pa;
                _root_token = 0;
                _space_id = space_id;
                _stage2_quarantined = true;
                return st;
            }
            host.release_stage2_root();
            return st;
        }
        if (root_pa == 0) {
            host.release_stage2_root();
            return hv_status::hw_fault;
        }
        _stage2 = {mmu.destroy, mmu.map, mmu.unmap, mmu.protect, mmu.flush};
        _owner_id = reinterpret_cast<uintptr_t>(&host);
        _owner_epoch = epoch;
        _root_pa = root_pa;
        _root_token = root_token;
        _space_id = space_id;
        ++_stage2_generation;
        return hv_status::ok;
    }

    hv_status domain::slat::destroy(hv &host) noexcept {
        if (_managed_slot != kInvalidManagedSlot)
            return hv_status::invalid_state;
        if (_root_pa == 0) {
            _stage2 = {};
            _owner_id = 0;
            _owner_epoch = 0;
            _stage2_quarantined = false;
            return hv_status::ok;
        }
        if (_owner_id != reinterpret_cast<uintptr_t>(&host))
            return hv_status::invalid_arg;
        if (_active_vcpus != 0)
            return hv_status::busy;
        if (!_stage2.destroy)
            return hv_status::unsupported;
        const auto st = _stage2.destroy(_root_pa);
        if (st != hv_status::ok) {
            // Backend teardown may have completed partial work before failing:
            // quarantine this root so only cleanup retry is permitted.
            _stage2_quarantined = true;
            return st;
        }
        _stage2 = {};
        _owner_id = 0;
        _owner_epoch = 0;
        _root_pa = 0;
        _root_token = 0;
        _space_id = 0;
        _stage2_quarantined = false;
        host.release_stage2_root();
        return hv_status::ok;
    }

    hv_status domain::slat::map(uint64_t gpa, uint64_t hpa, uint64_t size, mem_perm perm) noexcept {
        if (_root_pa == 0 || _stage2_quarantined || _managed_slot != kInvalidManagedSlot)
            return hv_status::invalid_state;
        if (size == 0 || (gpa & 0xfffu) || (hpa & 0xfffu) || (size & 0xfffu) || gpa + size < gpa || hpa + size < hpa)
            return hv_status::invalid_arg;
        if (!_stage2.map)
            return hv_status::unsupported;
        const auto st = _stage2.map(_root_pa, gpa, hpa, size, perm);
        if (st == hv_status::ok)
            ++_stage2_generation;
        return st;
    }

    hv_status domain::slat::unmap(uint64_t gpa, uint64_t size) noexcept {
        if (_root_pa == 0 || _stage2_quarantined || _managed_slot != kInvalidManagedSlot)
            return hv_status::invalid_state;
        if (size == 0 || (gpa & 0xfffu) || (size & 0xfffu) || gpa + size < gpa)
            return hv_status::invalid_arg;
        if (!_stage2.unmap)
            return hv_status::unsupported;
        const auto st = _stage2.unmap(_root_pa, gpa, size);
        if (st == hv_status::ok)
            ++_stage2_generation;
        return st;
    }

    hv_status domain::slat::protect(uint64_t gpa, uint64_t size, mem_perm perm) noexcept {
        if (_root_pa == 0 || _stage2_quarantined || _managed_slot != kInvalidManagedSlot)
            return hv_status::invalid_state;
        if (size == 0 || (gpa & 0xfffu) || (size & 0xfffu) || gpa + size < gpa)
            return hv_status::invalid_arg;
        if (!_stage2.protect)
            return hv_status::unsupported;
        const auto st = _stage2.protect(_root_pa, gpa, size, perm);
        if (st == hv_status::ok)
            ++_stage2_generation;
        return st;
    }

    hv_status domain::slat::flush() noexcept {
        if (_root_pa == 0 || _stage2_quarantined || _managed_slot != kInvalidManagedSlot)
            return hv_status::invalid_state;
        if (!_stage2.flush)
            return hv_status::unsupported;
        return _stage2.flush(_space_id, _root_token);
    }

    hv_status domain::slat::acquire_managed(hv &host) noexcept {
        if (_managed_slot != kInvalidManagedSlot || _root_pa != 0 || _owner_id != 0 || _stage2_quarantined)
            return hv_status::invalid_state;
        const uint64_t epoch = host.backend_epoch();
        if (!host.is_ready() || epoch == 0)
            return hv_status::invalid_state;
        const auto &mmu = host.mmu_dispatch();
        if (!mmu.managed_acquire || !mmu.managed_init || !mmu.managed_borrow || !mmu.managed_revoke ||
            !mmu.managed_root_token || !mmu.managed_accepts_vcpu || !mmu.managed_release)
            return hv_status::unsupported;
        if (!host.acquire_stage2_root())
            return hv_status::no_memory;
        uint32_t slot = kInvalidManagedSlot;
        const auto st = mmu.managed_acquire(slot);
        if (st != hv_status::ok) {
            host.release_stage2_root();
            return st;
        }
        if (slot == kInvalidManagedSlot) {
            host.release_stage2_root();
            return hv_status::hw_fault;
        }
        _managed = {mmu.managed_init, mmu.managed_borrow, mmu.managed_revoke, mmu.managed_can_edit,
                    mmu.managed_translate, mmu.managed_root_token, mmu.managed_accepts_vcpu, mmu.managed_generation,
                    mmu.managed_close, mmu.managed_release};
        _managed_slot = slot;
        _owner_id = reinterpret_cast<uintptr_t>(&host);
        _owner_epoch = epoch;
        return hv_status::ok;
    }

    hv_status domain::slat::init_managed(unsigned phys_addr_bits, const stage2_table_ops &tables,
                                  const stage2_control_ops &ctrl, uint64_t &out_root_token) noexcept {
        out_root_token = 0;
        if (_managed_slot == kInvalidManagedSlot || _stage2_quarantined || !_managed.init)
            return hv_status::invalid_state;
        if (_active_vcpus != 0)
            return hv_status::busy;
        uint64_t root_pa = 0;
        uint64_t root_token = 0;
        const auto st = _managed.init(_managed_slot, phys_addr_bits, tables, ctrl, root_pa, root_token);
        if (st != hv_status::ok)
            return st;
        ++_stage2_generation;
        out_root_token = root_token;
        return hv_status::ok;
    }

    hv_status domain::slat::borrow_mmu(hv_mmu &out) noexcept {
        out = {};
        if (_managed_slot == kInvalidManagedSlot || _stage2_quarantined || !_managed.borrow)
            return hv_status::invalid_state;
        return _managed.borrow(_managed_slot, out);
    }

    void domain::slat::revoke_mmu() noexcept {
        if (_managed_slot == kInvalidManagedSlot || !_managed.revoke)
            return;
        _managed.revoke(_managed_slot);
    }

    bool domain::slat::can_edit() const noexcept {
        if (_managed_slot == kInvalidManagedSlot || _stage2_quarantined || !_managed.can_edit)
            return false;
        return _managed.can_edit(_managed_slot);
    }

    hv_mmu_rc domain::slat::translate(uint64_t gpa, hv_mmu_map &out) const noexcept {
        if (_managed_slot == kInvalidManagedSlot || _stage2_quarantined || !_managed.translate)
            return hv_mmu_rc::inval;
        return _managed.translate(_managed_slot, gpa, out);
    }

    hv_status domain::slat::close_managed() noexcept {
        if (_managed_slot == kInvalidManagedSlot || !_managed.close)
            return hv_status::invalid_state;
        if (_active_vcpus != 0)
            return hv_status::busy;
        return _managed.close(_managed_slot);
    }

    hv_status domain::slat::release_managed(hv &host) noexcept {
        if (_managed_slot == kInvalidManagedSlot) {
            if (_root_pa != 0 || _owner_id != 0 || _stage2_quarantined)
                return hv_status::invalid_state;
            return hv_status::ok;
        }
        if (_owner_id != reinterpret_cast<uintptr_t>(&host))
            return hv_status::invalid_arg;
        if (_active_vcpus != 0)
            return hv_status::busy;
        if (!_managed.release)
            return hv_status::unsupported;
        const auto st = _managed.release(_managed_slot);
        if (st != hv_status::ok) {
            if (st == hv_status::hw_fault)
                _stage2_quarantined = true;
            return st;
        }
        _managed = {};
        _managed_slot = kInvalidManagedSlot;
        _owner_id = 0;
        _owner_epoch = 0;
        _stage2_quarantined = false;
        host.release_stage2_root();
        return hv_status::ok;
    }

    bool domain::slat::closed() const noexcept {
        return _managed_slot == kInvalidManagedSlot && _root_pa == 0 && !_stage2_quarantined && _active_vcpus == 0;
    }
}  // namespace syle
