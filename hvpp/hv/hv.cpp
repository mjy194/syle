#include "hv.hpp"

namespace syle {

    namespace {
        constinit uint64_t next_hv_backend_epoch = 0;
    }  // namespace

    hv::~hv() noexcept {
        if (_resources_owned || _service_registered || _active_mems != 0)
            __builtin_trap();
    }

    uint64_t hv::allocate_backend_epoch() noexcept {
        uint64_t current = __atomic_load_n(&next_hv_backend_epoch, __ATOMIC_RELAXED);
        for (;;) {
            if (current == UINT64_MAX)
                return 0u;
            const uint64_t next = current + 1u;
            if (__atomic_compare_exchange_n(&next_hv_backend_epoch, &current, next, false, __ATOMIC_RELAXED,
                                            __ATOMIC_RELAXED)) {
                return next;
            }
        }
    }

    hv_status hv::make_vm(hvm &domain, const hv_cpu_controls &controls) noexcept {
        detail::aperture_borrow membership(domain._membership);
        if (!membership || domain._owner)
            return hv_status::busy;
        const auto st = domain._mem.acquire_managed(*this);
        if (st != hv_status::ok)
            return st;
        domain._owner = this;
        domain._controls = controls;
        return hv_status::ok;
    }

    hv_status hvm::make_cpu(uint32_t id) noexcept {
        if (id >= kMaxCpus)
            return hv_status::invalid_arg;
        detail::aperture_borrow membership(_membership);
        if (!membership)
            return hv_status::busy;
        if (!_owner || !bound_to_locked(*_owner))
            return hv_status::invalid_state;
        auto &slot = _slots[id];
        const auto created = _owner->make_cpu(slot, id, _mem);
        if (created != hv_status::ok)
            return created;
        slot.cpu()._domain = this;
        const auto configured = slot->set_controls(_controls);
        if (configured != hv_status::ok) {
            // A failed rollback retains the member for the ordinary drain path.
            // The new member is not attached yet. Do not re-enter destroy_cpu
            // while this operation holds the membership guard.
            const auto rollback = slot.destroy(_mem);
            if (rollback != hv_status::ok) {
                _closing = true;
                return rollback;
            }
        }
        return configured;
    }

    hv_status hvm::destroy_cpu(uint32_t id) noexcept {
        if (id >= kMaxCpus)
            return hv_status::invalid_arg;
        detail::aperture_borrow membership(_membership);
        if (!membership || _attached[id])
            return hv_status::busy;
        return _slots[id].destroy(_mem);
    }

    hv_status hvm::close() noexcept {
        detail::aperture_borrow membership(_membership);
        if (!membership)
            return hv_status::busy;
        if (!_owner)
            return hv_status::ok;
        if (_borrower || _mem.active_vcpus() != 0)
            return hv_status::busy;
        _closing = true;
        if (!_root_closed) {
            _mem.revoke_mmu();
            const auto st = _mem.close_managed();
            if (st != hv_status::ok)
                return st;
            _root_closed = true;
        }
        const auto st = _mem.release_managed(*_owner);
        if (st != hv_status::ok)
            return st;
        _owner = nullptr;
        _controls = {};
        _initialized = _closing = _root_closed = false;
        return hv_status::ok;
    }

    const detail::memory_breakpoints *hvcpu::breakpoints() const noexcept {
        return _domain && _domain->_breakpoint_client ? &_domain->_breakpoints : nullptr;
    }

    detail::aperture_edit hvcpu::hold_breakpoint_step() const noexcept {
        const auto *bp = breakpoints();
        return detail::aperture_edit(bp ? &bp->gate() : nullptr);
    }

    bool hvm::breakpoint_platform_locked() const noexcept {
        return _owner && !_controls.enable_nested && _owner->vendor() == hv_vendor::intel_vmx;
    }

    hv_status hvm::set_memory_breakpoint(uint64_t gpa, uint64_t size, uint64_t &out_id) noexcept {
        out_id = 0;
        if (!detail::memory_breakpoints::valid_range(gpa, size))
            return hv_status::invalid_arg;
        detail::aperture_borrow membership(_membership);
        if (!membership)
            return hv_status::busy;
        if (!_owner || !_borrower || !bound_to_locked(*_owner))
            return hv_status::invalid_state;
        if (!_breakpoint_client)
            return hv_status::unsupported;
        detail::aperture_borrow bp_edit(_breakpoints.gate());
        if (!bp_edit)
            return hv_status::busy;
        if (!_breakpoint_view.ready())
            return hv_status::invalid_state;
        return _breakpoints.arm(_breakpoint_view, gpa, size, out_id);
    }

    hv_status hvm::clear_memory_breakpoint(uint64_t id) noexcept {
        if (!id)
            return hv_status::invalid_arg;
        detail::aperture_borrow membership(_membership);
        if (!membership)
            return hv_status::busy;
        if (!_borrower)
            return hv_status::invalid_state;
        if (!_breakpoint_client)
            return hv_status::unsupported;
        detail::aperture_borrow bp_edit(_breakpoints.gate());
        if (!bp_edit)
            return hv_status::busy;
        return _breakpoints.clear(id);
    }

    int64_t hv::acquire() noexcept {
        if (!_resources.acquire)
            return 0;
        /* A callback can acquire partially before reporting failure. Ownership is
         * recorded first and remains set until an explicit release succeeds. */
        _resources_owned = true;
        return _resources.acquire(_resource_context) ? -SYLE_HV_EQUARANTINED : 0;
    }

    int64_t hv::release() noexcept {
        if (_service_registered && _service.drain(_service_context))
            return -SYLE_HV_EQUARANTINED;
        if (_resources_owned) {
            if (_resources.release(_resource_context))
                return -SYLE_HV_EQUARANTINED;
            _resources_owned = false;
        }
        return 0;
    }

    bool hv::accepts_service(const hv_instance_service *service, void *context) const noexcept {
        return service && service->drain &&
               (!_service_registered || (_service.drain == service->drain && _service_context == context));
    }

    bool hv::register_service(const hv_instance_service *service, void *context) noexcept {
        if (!accepts_service(service, context))
            return false;
        if (_service_registered)
            return true;
        _service = *service;
        _service_context = context;
        _service_registered = true;
        return true;
    }

    void hv::reset() noexcept {
        _resources = {};
        _resource_context = nullptr;
        _service = {};
        _service_context = nullptr;
        _service_registered = false;
        _iommu = nullptr;
        _ready = false;
        _enable_pcpu = nullptr;
        _disable_pcpu = nullptr;
        _cpu_factory = nullptr;
        _mmu_dispatch = {};
        _caps = {};
        _host_ops = {};
    }

}  // namespace syle
