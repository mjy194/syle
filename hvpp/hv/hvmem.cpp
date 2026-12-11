#include "hvmem.hpp"

#include "hv.hpp"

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

    hvmem::hvmem(const physical_backing_ops &backing, const memory_consumers &consumers) noexcept
        : _backing(backing), _consumers(consumers) {
        if (!backing.empty || !backing.ready || !backing.quarantined || !backing.release)
            __builtin_trap();
    }

    hvmem::~hvmem() noexcept {
        if (!closed() || _published)
            __builtin_trap();
    }

    bool hvmem::bound_to(const hv &host) const noexcept {
        return valid() && host.is_ready() &&
               _owner_id == reinterpret_cast<uintptr_t>(&host) && _owner_epoch != 0 &&
               _owner_epoch == host.backend_epoch();
    }

    hv_status hvmem::init(hv &host, uint16_t space_id) noexcept {
        if (_backing.empty != nullptr || _managed_slot != kInvalidManagedSlot || _root_pa != 0 || _owner_id != 0 ||
            _stage2_quarantined)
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

    hv_status hvmem::destroy(hv &host) noexcept {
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

    hv_status hvmem::map(uint64_t gpa, uint64_t hpa, uint64_t size, mem_perm perm) noexcept {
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

    hv_status hvmem::unmap(uint64_t gpa, uint64_t size) noexcept {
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

    hv_status hvmem::protect(uint64_t gpa, uint64_t size, mem_perm perm) noexcept {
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

    hv_status hvmem::flush() noexcept {
        if (_root_pa == 0 || _stage2_quarantined || _managed_slot != kInvalidManagedSlot)
            return hv_status::invalid_state;
        if (!_stage2.flush)
            return hv_status::unsupported;
        return _stage2.flush(_space_id, _root_token);
    }

    hv_status hvmem::acquire_managed(hv &host) noexcept {
        if (_backing.empty != nullptr || _managed_slot != kInvalidManagedSlot || _root_pa != 0 || _owner_id != 0 ||
            _stage2_quarantined)
            return hv_status::invalid_state;
        const uint64_t epoch = host.backend_epoch();
        if (!host.is_ready() || epoch == 0)
            return hv_status::invalid_state;
        const auto &mmu = host.mmu_dispatch();
        if (!mmu.managed_acquire || !mmu.managed_init || !mmu.managed_borrow || !mmu.managed_revoke ||
            !mmu.managed_root_token || !mmu.managed_release)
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
                    mmu.managed_translate, mmu.managed_root_token, mmu.managed_close, mmu.managed_release};
        _managed_slot = slot;
        _owner_id = reinterpret_cast<uintptr_t>(&host);
        _owner_epoch = epoch;
        return hv_status::ok;
    }

    hv_status hvmem::init_managed(unsigned phys_addr_bits, const stage2_table_ops &tables,
                                  const stage2_control_ops &ctrl, uint64_t &out_root_token) noexcept {
        out_root_token = 0;
        if (_managed_slot == kInvalidManagedSlot || _stage2_quarantined || !_managed.init)
            return hv_status::invalid_state;
        uint64_t root_pa = 0;
        uint64_t root_token = 0;
        const auto st = _managed.init(_managed_slot, phys_addr_bits, tables, ctrl, root_pa, root_token);
        if (st != hv_status::ok)
            return st;
        _root_pa = root_pa;
        _root_token = root_token;
        ++_stage2_generation;
        out_root_token = root_token;
        return hv_status::ok;
    }

    hv_status hvmem::borrow_mmu(abi::hv_mmu &out) noexcept {
        out = {};
        if (_managed_slot == kInvalidManagedSlot || _stage2_quarantined || !_managed.borrow)
            return hv_status::invalid_state;
        return _managed.borrow(_managed_slot, out);
    }

    void hvmem::revoke_mmu() noexcept {
        if (_managed_slot == kInvalidManagedSlot || !_managed.revoke)
            return;
        _managed.revoke(_managed_slot);
    }

    bool hvmem::can_edit() const noexcept {
        if (_managed_slot == kInvalidManagedSlot || _stage2_quarantined || !_managed.can_edit)
            return false;
        return _managed.can_edit(_managed_slot);
    }

    abi::hv_mmu_rc hvmem::translate(uint64_t gpa, abi::hv_mmu_map &out) const noexcept {
        if (_managed_slot == kInvalidManagedSlot || _stage2_quarantined || !_managed.translate)
            return abi::hv_mmu_rc::inval;
        return _managed.translate(_managed_slot, gpa, out);
    }

    hv_status hvmem::close_managed() noexcept {
        if (_managed_slot == kInvalidManagedSlot || !_managed.close)
            return hv_status::invalid_state;
        const auto st = _managed.close(_managed_slot);
        if (st == hv_status::ok) {
            _root_pa = 0;
            _root_token = 0;
        }
        return st;
    }

    hv_status hvmem::release_managed(hv &host) noexcept {
        if (_managed_slot == kInvalidManagedSlot) {
            _managed = {};
            _owner_id = 0;
            _owner_epoch = 0;
            _root_pa = 0;
            _root_token = 0;
            _stage2_quarantined = false;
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
        _root_pa = 0;
        _root_token = 0;
        _stage2_quarantined = false;
        host.release_stage2_root();
        return hv_status::ok;
    }

    bool hvmem::bind_provider(const void *provider) noexcept {
        if (_managed_slot != kInvalidManagedSlot || _root_pa != 0 || _owner_id != 0 || _stage2_quarantined)
            return false;
        if (!provider || (_provider && _provider != provider))
            return false;
        _provider = provider;
        return true;
    }

    bool hvmem::can_release() const noexcept {
        return _provider && (!_published || (_consumers.can_release && _consumers.can_release(_consumers.context)));
    }

    bool hvmem::can_retain() const noexcept {
        return _provider && (_consumers.can_retain && _consumers.can_retain(_consumers.context));
    }

    bool hvmem::closed() const noexcept {
        if (_backing.empty) {
            return !_busy && (_phase == memory_phase::empty || _phase == memory_phase::closed) &&
                   _backing.empty(_backing.context);
        }
        return !_busy && _managed_slot == kInvalidManagedSlot && _root_pa == 0 && !_stage2_quarantined && _active_vcpus == 0;
    }

    bool hvmem::can_reset(bool retained) const noexcept {
        return !_busy && (retained ? _phase == memory_phase::retained : closed());
    }

    bool hvmem::open(bool (*prepare)(void *), void *context) noexcept {
        if (_managed_slot != kInvalidManagedSlot || _root_pa != 0 || _owner_id != 0 || _stage2_quarantined)
            return false;
        if (!prepare || !closed() || !_provider || _generation == UINT64_MAX)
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
        _published = true;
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
        if (!can_release())
            return false;
        _phase = memory_phase::closing;
        if (!_backing.release(_backing.context)) {
            _phase = _backing.quarantined(_backing.context) ? memory_phase::quarantined : memory_phase::failed;
            return false;
        }
        _published = false;
        _phase = memory_phase::closed;
        return true;
    }

    bool hvmem::retain() noexcept {
        operation_guard operation(_busy);
        if (!operation)
            return false;
        if (_phase != memory_phase::published && _phase != memory_phase::retained)
            return false;
        if (!_backing.ready(_backing.context) || _backing.quarantined(_backing.context) || !can_retain())
            return false;
        _phase = memory_phase::retained;
        return true;
    }

    bool hvmem::reinitialize(bool (*prepare)(void *), void *context) noexcept {
        operation_guard operation(_busy);
        if (!operation)
            return false;
        if (!prepare || _phase != memory_phase::retained || _generation == UINT64_MAX || !can_retain())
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
        return {_phase, _generation, _published, _provider, _consumers.machine};
    }
}  // namespace syle
