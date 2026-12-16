#include <hv/hv.hpp>
#include <hv/hvcpu.hpp>

#include <new>
#include <type_traits>
#include "detail/backend_contract.hpp"
#include "hvm_storage.hpp"
#include "hvcpu_scalar_io.hpp"
#include "vmx/nested/l2_config.hpp"

namespace syle {

    hv_status hv::make_cpu(hvcpu_slot &slot, uint32_t vcpu_id, hvmem &mem) const noexcept {
        if (!_ready || !_cpu_factory)
            return hv_status::invalid_state;
        if (!mem.bound_to(*this))
            return hv_status::invalid_arg;
        if (!mem.accepts_vcpu())
            return hv_status::invalid_state;
        return _cpu_factory(slot, vcpu_id, mem, _host_ops);
    }

    hv_status hv::destroy_cpu(hvcpu_slot &slot, hvmem &mem) noexcept {
        return slot.destroy(mem);
    }

    const detail::mmu_dispatch &hv::mmu_dispatch() const noexcept {
        static constinit const detail::mmu_dispatch empty{};
        return _mmu_dispatch ? *_mmu_dispatch : empty;
    }

    hv_status hvcpu::run_with_io(hv_exit &out) noexcept {
        const auto ready = io_state().admission();
        if (ready != hv_status::ok)
            return ready;
        const auto st = run(out);
        if (st != hv_status::ok)
            return st;
        return io_state().prepare(out, nested_l2_active(),
                           [this](hv_gprs &r) noexcept { return get_regs(r); });
    }

    hv_status hvcpu::complete_io(hv_io_id id, hv_io_reply reply) noexcept {
        return io_state().complete(id, reply, [this](hv_gprs &r) noexcept { return get_regs(r); },
                            [this](const hv_gprs &r) noexcept { return set_regs(r); });
    }

    bool hvcpu::io_pending() const noexcept { return io_state().pending(); }

    hvcpu::hvcpu() noexcept {
        using io = detail::scalar_io::retirement;
        static_assert(sizeof(io) <= sizeof(_io_storage) && alignof(io) <= 8);
        static_assert(std::is_trivially_destructible_v<io>);
        ::new (_io_storage) io{};
    }

    detail::scalar_io::retirement &hvcpu::io_state() noexcept {
        return *__builtin_launder(reinterpret_cast<detail::scalar_io::retirement *>(_io_storage));
    }

    const detail::scalar_io::retirement &hvcpu::io_state() const noexcept {
        return *__builtin_launder(reinterpret_cast<const detail::scalar_io::retirement *>(_io_storage));
    }

    detail::nested_l2_register_view detail::nested_l2_registers(const hv_nested_l2_config &cfg) noexcept {
        return {cfg.gprs, cfg.sregs};
    }

    hv_status hvcpu::sync_nested_l2_vmcs(uint64_t l2_exec_vmcs_pa, const hv_gprs &gprs,
                                         const hv_sregs &sregs) noexcept {
        hv_nested_l2_config cfg{};
        cfg.gprs = gprs;
        cfg.sregs = sregs;
        cfg.cr0_read_shadow = sregs.cr0;
        cfg.cr4_read_shadow = sregs.cr4;
        return sync_nested_l2_vmcs_config(l2_exec_vmcs_pa, cfg);
    }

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

    struct hvm::state_type {
        mutable detail::aperture_gate _membership{};
        hv *_owner{};
        hv_cpu_controls _controls{};
        bool _initialized{};
        bool _closing{};
        bool _root_closed{};
        const vm *_borrower{};
        bool _attached[kMaxCpus]{};
        // Established before the first CPU and revoked only after the
        // last CPU is destroyed. CPU readers see a stable opt-in mode.
        bool _breakpoint_client{};
        hv_mmu _breakpoint_view{};
        detail::memory_breakpoints _breakpoints{};
        hvmem _mem{};
        hvcpu_slot _slots[kMaxCpus]{};
    };

    hvm::hvm() noexcept {
        static_assert(sizeof(state_type) <= sizeof(_state_storage) && alignof(state_type) <= 64);
        ::new (_state_storage) state_type{};
    }

    hvm::~hvm() noexcept {
        state().~state_type();
    }

    hvm::state_type &hvm::state() noexcept {
        return *__builtin_launder(reinterpret_cast<state_type *>(_state_storage));
    }

    const hvm::state_type &hvm::state() const noexcept {
        return *__builtin_launder(reinterpret_cast<const state_type *>(_state_storage));
    }

    detail::aperture_gate &hvm::membership_gate() const noexcept {
        return state()._membership;
    }

    detail::aperture_edit hvm::memory_view::hold_topology_edit() const noexcept {
        return detail::aperture_edit(_topology_owner ? &_topology_owner->state()._breakpoints.gate() : nullptr);
    }

    bool hvm::memory_view::permits_mapping(const detail::aperture_edit &edit, uint64_t gpa,
                                            uint64_t size) const noexcept {
        const auto *policy = _topology_owner ? &_topology_owner->state()._breakpoints : nullptr;
        return edit.holds(policy ? &policy->gate() : nullptr) && (!policy || !policy->overlaps(gpa, size));
    }

    hv_status hvm::init_memory(unsigned bits, const stage2_table_ops &tables,
                                         const stage2_control_ops &control) noexcept {
        detail::aperture_borrow membership(state()._membership);
        if (!membership)
            return hv_status::busy;
        if (!state()._owner || state()._closing || state()._initialized)
            return hv_status::invalid_state;
        uint64_t token{};
        const auto st = state()._mem.init_managed(bits, tables, control, token);
        state()._initialized = st == hv_status::ok;
        return st;
    }

    bool hvm::bound_to(const hv &owner) const noexcept {
        detail::aperture_borrow membership(state()._membership);
        return membership && bound_to_locked(owner);
    }

    hvcpu *hvm::cpu(uint32_t id) noexcept { return cpu_locked(id); }

    uint32_t hvm::active_cpus() const noexcept { return state()._mem.active_vcpus(); }

    bool hvm::bound_to_locked(const hv &owner) const noexcept {
        return state()._owner == &owner && !state()._closing && state()._initialized && state()._mem.bound_to(owner);
    }

    hvcpu *hvm::cpu_locked(uint32_t id) noexcept {
        return id < kMaxCpus && state()._slots[id].active() ? &state()._slots[id].cpu() : nullptr;
    }

    hv_status hvm::borrow_memory_locked(const vm &holder, const hv *expected_owner, memory_view &out,
                                              bool breakpoint_client) noexcept {
        out = {};
        if (!state()._owner || (expected_owner && expected_owner != state()._owner) || !bound_to_locked(*state()._owner))
            return hv_status::invalid_state;
        if (state()._borrower || (breakpoint_client && state()._mem.active_vcpus() != 0u))
            return hv_status::busy;
        if (breakpoint_client && !breakpoint_platform_locked())
            return hv_status::unsupported;
        hv_mmu internal{};
        const auto st = state()._mem.borrow_mmu(internal);
        if (st != hv_status::ok)
            return st;
        if (!internal.bound()) {
            state()._mem.revoke_mmu();
            return hv_status::invalid_state;
        }
        if (breakpoint_client)
            state()._breakpoint_view = internal;
        state()._breakpoint_client = breakpoint_client;
        state()._borrower = &holder;
        out = internal;
        out._topology_owner = breakpoint_client ? this : nullptr;
        return hv_status::ok;
    }

    bool hvm::return_memory_locked(const vm &holder) noexcept {
        if (state()._borrower != &holder)
            return false;
        for (bool attached : state()._attached)
            if (attached)
                return false;
        if (state()._breakpoint_client) {
            if (state()._mem.active_vcpus() != 0u)
                return false;
            detail::aperture_borrow bp_edit(state()._breakpoints.gate());
            if (!bp_edit)
                return false;
            state()._breakpoints.clear_all();
            state()._breakpoint_view = {};
            state()._breakpoint_client = false;
        }
        state()._mem.revoke_mmu();
        state()._borrower = nullptr;
        return true;
    }

    bool hvm::attach_cpu_locked(const vm &holder, uint32_t id, const hvcpu &member) noexcept {
        if (id >= kMaxCpus || state()._borrower != &holder || state()._closing || cpu_locked(id) != &member || state()._attached[id])
            return false;
        state()._attached[id] = true;
        return true;
    }

    bool hvm::detach_cpu_locked(const vm &holder, uint32_t id, const hvcpu &member) noexcept {
        if (id >= kMaxCpus || state()._borrower != &holder || cpu_locked(id) != &member || !state()._attached[id] ||
            member.io_pending())
            return false;
        state()._attached[id] = false;
        return true;
    }

    bool hvm::sole_attached_locked(const vm &holder, uint32_t id, const hvcpu &member) noexcept {
        return state()._borrower == &holder && state()._initialized && !state()._closing && state()._mem.active_vcpus() == 1u &&
               id < kMaxCpus && state()._attached[id] && cpu_locked(id) == &member;
    }

    hv_status hv::make_vm(hvm &domain, const hv_cpu_controls &controls) noexcept {
        detail::aperture_borrow membership(domain.state()._membership);
        if (!membership || domain.state()._owner)
            return hv_status::busy;
        const auto st = domain.state()._mem.acquire_managed(*this);
        if (st != hv_status::ok)
            return st;
        domain.state()._owner = this;
        domain.state()._controls = controls;
        return hv_status::ok;
    }

    hv_status hvm::make_cpu(uint32_t id) noexcept {
        if (id >= kMaxCpus)
            return hv_status::invalid_arg;
        detail::aperture_borrow membership(state()._membership);
        if (!membership)
            return hv_status::busy;
        if (!state()._owner || !bound_to_locked(*state()._owner))
            return hv_status::invalid_state;
        auto &slot = state()._slots[id];
        const auto created = state()._owner->make_cpu(slot, id, state()._mem);
        if (created != hv_status::ok)
            return created;
        slot.cpu()._domain = this;
        const auto configured = slot->set_controls(state()._controls);
        if (configured != hv_status::ok) {
            // A failed rollback retains the member for the ordinary drain path.
            // The new member is not attached yet. Do not re-enter destroy_cpu
            // while this operation holds the membership guard.
            const auto rollback = slot.destroy(state()._mem);
            if (rollback != hv_status::ok) {
                state()._closing = true;
                return rollback;
            }
        }
        return configured;
    }

    hv_status hvm::destroy_cpu(uint32_t id) noexcept {
        if (id >= kMaxCpus)
            return hv_status::invalid_arg;
        detail::aperture_borrow membership(state()._membership);
        if (!membership || state()._attached[id])
            return hv_status::busy;
        return state()._slots[id].destroy(state()._mem);
    }

    hv_status hvm::close() noexcept {
        detail::aperture_borrow membership(state()._membership);
        if (!membership)
            return hv_status::busy;
        if (!state()._owner)
            return hv_status::ok;
        if (state()._borrower || state()._mem.active_vcpus() != 0)
            return hv_status::busy;
        state()._closing = true;
        if (!state()._root_closed) {
            state()._mem.revoke_mmu();
            const auto st = state()._mem.close_managed();
            if (st != hv_status::ok)
                return st;
            state()._root_closed = true;
        }
        const auto st = state()._mem.release_managed(*state()._owner);
        if (st != hv_status::ok)
            return st;
        state()._owner = nullptr;
        state()._controls = {};
        state()._initialized = state()._closing = state()._root_closed = false;
        return hv_status::ok;
    }

    const detail::memory_breakpoints *hvcpu::breakpoints() const noexcept {
        return _domain && _domain->state()._breakpoint_client ? &_domain->state()._breakpoints : nullptr;
    }

    detail::aperture_edit hvcpu::hold_breakpoint_step() const noexcept {
        const auto *bp = breakpoints();
        return detail::aperture_edit(bp ? &bp->gate() : nullptr);
    }

    bool hvm::breakpoint_platform_locked() const noexcept {
        return state()._owner && !state()._controls.enable_nested && state()._owner->vendor() == hv_vendor::intel_vmx;
    }

    hv_status hvm::set_memory_breakpoint(uint64_t gpa, uint64_t size, uint64_t &out_id) noexcept {
        out_id = 0;
        if (!detail::memory_breakpoints::valid_range(gpa, size))
            return hv_status::invalid_arg;
        detail::aperture_borrow membership(state()._membership);
        if (!membership)
            return hv_status::busy;
        if (!state()._owner || !state()._borrower || !bound_to_locked(*state()._owner))
            return hv_status::invalid_state;
        if (!state()._breakpoint_client)
            return hv_status::unsupported;
        detail::aperture_borrow bp_edit(state()._breakpoints.gate());
        if (!bp_edit)
            return hv_status::busy;
        if (!state()._breakpoint_view.ready())
            return hv_status::invalid_state;
        return state()._breakpoints.arm(state()._breakpoint_view, gpa, size, out_id);
    }

    hv_status hvm::clear_memory_breakpoint(uint64_t id) noexcept {
        if (!id)
            return hv_status::invalid_arg;
        detail::aperture_borrow membership(state()._membership);
        if (!membership)
            return hv_status::busy;
        if (!state()._borrower)
            return hv_status::invalid_state;
        if (!state()._breakpoint_client)
            return hv_status::unsupported;
        detail::aperture_borrow bp_edit(state()._breakpoints.gate());
        if (!bp_edit)
            return hv_status::busy;
        return state()._breakpoints.clear(id);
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
