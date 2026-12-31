#include "slat.hpp"

#include <hv/hv.hpp>
#include <hv/vp.hpp>
#include <new>
#include "backend/hv_backend.hpp"
#include "../support/aperture_gate.hpp"

namespace syle {

    struct domain::state_type {
        mutable detail::aperture_gate _membership{};
        hv *_owner{};
        hv_cpu_controls _controls{};
        bool _initialized{};
        bool _closing{};
        bool _root_closed{};
        // Low bits hold the admitted CPU id + 1 (or the selection turn).
        // STOP is sticky across retirement until management explicitly resumes.
        static constexpr uint16_t turn_member_mask = 0xffu, turn_group_bit = 0x4000u, turn_stop = 0x8000u;
        uint16_t _turn_state{};
        uint32_t _group_mask{};
        const void *_borrower{};
        bool _attached[kMaxCpus]{};
        // Established before the first CPU and revoked only after the
        // last CPU is destroyed. CPU readers see a stable opt-in mode.
        bool _breakpoint_client{};
        hv_mmu _breakpoint_view{};
        // The domain owns both the watched ranges and their entry/topology gate.
        struct breakpoint_range {
            uint64_t gpa{}, size{}, id{};
        };
        mutable detail::aperture_gate _breakpoint_gate{};
        static constexpr unsigned kBreakpointCapacity = 16u;
        breakpoint_range _breakpoint_ranges[kBreakpointCapacity]{};
        uint64_t _last_breakpoint_id{};
        slat _mem{};
        mapping_policy _policy{};
        uint64_t _policy_epoch{};
        struct cpu_record {
            alignas(detail::kDomainVpBackingAlign) std::byte storage[detail::kDomainVpBackingBytes]{};
            uintptr_t mem_id{};
            bool occupied{};
        };
        cpu_record _slots[kMaxCpus]{};

        static constexpr uint64_t kPage = 4096u;
        static constexpr uint64_t kLimit = UINT64_C(1) << 48;
        static constexpr uint64_t kMaxSize = kPage * 64u;

        [[nodiscard]] static bool valid_breakpoint_range(uint64_t gpa, uint64_t size) noexcept {
            return size && size <= kMaxSize && !(gpa & (kPage - 1u)) &&
                   !(size & (kPage - 1u)) && gpa < kLimit && size <= kLimit - gpa;
        }

        [[nodiscard]] detail::aperture_gate &breakpoint_gate() const noexcept { return _breakpoint_gate; }

        // The caller pins the range set, and its own range cannot wrap.
        [[nodiscard]] bool overlaps_breakpoint(uint64_t gpa, uint64_t size) const noexcept {
            for (const auto &r : _breakpoint_ranges)
                if (r.id && gpa < r.gpa + r.size && r.gpa < gpa + size)
                    return true;
            return false;
        }

        // Called only with the exclusive gate and a live, published MMU.
        [[nodiscard]] hv_status arm_breakpoint(const hv_mmu &mmu, uint64_t gpa, uint64_t size, uint64_t &id) noexcept {
            if (overlaps_breakpoint(gpa, size))
                return hv_status::invalid_arg;
            if (_last_breakpoint_id == UINT64_MAX)
                return hv_status::invalid_state;
            breakpoint_range *free = nullptr;
            for (auto &r : _breakpoint_ranges)
                if (!r.id) {
                    free = &r;
                    break;
                }
            if (!free)
                return hv_status::no_memory;
            for (uint64_t off = 0; off < size; off += kPage) {
                hv_mmu_map mapping{};
                const auto rc = mmu.xlate(gpa + off, mapping);
                if (rc != hv_mmu_rc::miss)
                    return rc == hv_mmu_rc::ok ? hv_status::invalid_arg : hv_status::hw_fault;
            }
            id = ++_last_breakpoint_id;
            *free = {gpa, size, id};
            return hv_status::ok;
        }

        [[nodiscard]] hv_status clear_breakpoint(uint64_t id) noexcept {
            if (!id)
                return hv_status::invalid_arg;
            for (auto &r : _breakpoint_ranges)
                if (r.id == id) {
                    r = {};
                    return hv_status::ok;
                }
            return hv_status::invalid_arg;
        }

        void clear_breakpoints() noexcept {
            for (auto &r : _breakpoint_ranges)
                r = {};
            // Do not reuse old IDs when the owner rebinds the MMU view.
        }

        // Raw exit bits are not a decoded access. Only the already
        // verified final-data observation is accepted as a typed hit.
        [[nodiscard]] hv_status observe_breakpoint(hv_exit &ex) const noexcept {
            if (ex.reason != exit_reason::ept_npt_violation)
                return hv_status::ok;
            for (const auto &r : _breakpoint_ranges) {
                if (!r.id)
                    continue;
                // With any watch active, an unknown GPA cannot prove
                // non-membership. Do not hand it to legacy dispatch.
                if (!(ex.valid_fields & kHvExitValidGuestPhys))
                    return hv_status::hw_fault;
                if (ex.guest_phys < r.gpa || ex.guest_phys - r.gpa >= r.size)
                    continue;
                const auto data = ex.translated_data();
                if (data.kind != hv_translated_data_kind::read && data.kind != hv_translated_data_kind::write)
                    return hv_status::hw_fault; // Never dispatch an ambiguous hit as legacy MMIO.
                ex.memory_breakpoint = {r.id, data.guest_phys, data.kind};
                ex.reason = exit_reason::memory_breakpoint;
                break;
            }
            return hv_status::ok;
        }
    };

    domain::domain() noexcept {
        static_assert(sizeof(state_type) <= sizeof(_state_storage) && alignof(state_type) <= 64);
        ::new (_state_storage) state_type{};
    }

    domain::~domain() noexcept {
        for (const auto &slot : state()._slots)
            if (slot.occupied)
                __builtin_trap();
        state().~state_type();
    }

    domain::state_type &domain::state() noexcept {
        return *__builtin_launder(reinterpret_cast<state_type *>(_state_storage));
    }

    const domain::state_type &domain::state() const noexcept {
        return *__builtin_launder(reinterpret_cast<const state_type *>(_state_storage));
    }

    detail::aperture_gate &domain::membership_gate() const noexcept {
        return state()._membership;
    }

    detail::aperture_edit domain::slat_view::hold_topology_edit() const noexcept {
        return detail::aperture_edit(_topology_owner ? &_topology_owner->state().breakpoint_gate() : nullptr);
    }

    bool domain::slat_view::permits_mapping(const detail::aperture_edit &edit, uint64_t gpa,
                                            uint64_t size) const noexcept {
        const auto *policy = _topology_owner ? &_topology_owner->state() : nullptr;
        return edit.holds(policy ? &policy->breakpoint_gate() : nullptr) &&
               (!policy || !policy->overlaps_breakpoint(gpa, size));
    }

    bool domain::slat_view::authorized(uint64_t gpa, uint64_t hpa, uint64_t size,
                                       uint8_t perm, uint8_t cache) const noexcept {
        // Private backend test views have no domain. All VM borrows set this
        // pointer, including those that do not opt into breakpoint tracking.
        if (!_mapping_owner) return bound();
        if (!bound()) return false;
        const auto &s = _mapping_owner->state();
        return s._initialized && !s._closing && s._policy_epoch &&
               s._policy.allows(s._policy.ctx, s._policy_epoch, gpa, hpa, size, perm, cache);
    }

    hv_status domain::init_slat(unsigned bits, const stage2_table_ops &tables,
                                const stage2_control_ops &control, const mapping_policy &policy) noexcept {
        detail::aperture_borrow membership(state()._membership);
        if (!membership)
            return hv_status::busy;
        if (!state()._owner || state()._closing || state()._initialized)
            return hv_status::invalid_state;
        if (!policy)
            return hv_status::invalid_arg;
        const auto epoch = policy.bind(policy.ctx, policy.owner);
        if (!epoch) return hv_status::busy;
        uint64_t token{};
        const auto st = state()._mem.init_managed(bits, tables, control, token);
        if (st != hv_status::ok) {
            policy.release(policy.ctx, epoch);
            return st;
        }
        state()._policy = policy;
        state()._policy_epoch = epoch;
        state()._initialized = true;
        return hv_status::ok;
    }

    bool domain::bound_to(const hv &owner) const noexcept {
        detail::aperture_borrow membership(state()._membership);
        return membership && bound_to_locked(owner);
    }

    vp *domain::get_vp(uint32_t id) noexcept { return cpu_locked(id); }

    uint32_t domain::active_vps() const noexcept { return state()._mem.active_vcpus(); }

    domain::turn::turn(domain *owner, const detail::aperture_edit &membership, uint32_t cpu_id) noexcept : _owner(owner) {
        if (!_owner) {
            _status = hv_status::ok;
            return;
        }
        auto &s = _owner->state();
        if (!membership.holds(&s._membership)) {
            _status = hv_status::busy;
            return;
        }
        static_assert(kMaxCpus + 1u <= state_type::turn_member_mask);
        // kMaxCpus is the selection turn, not a vCPU slot.
        if (cpu_id > kMaxCpus || !s._borrower || s._closing || !s._initialized ||
            (cpu_id < kMaxCpus && (!s._attached[cpu_id] || !s._slots[cpu_id].occupied)))
            return;
        uint16_t idle = 0u;
        const auto active = static_cast<uint16_t>(cpu_id + 1u);
        _status = __atomic_compare_exchange_n(&s._turn_state, &idle, active, false,
                                               __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)
                      ? hv_status::ok : hv_status::busy;
    }

    domain::turn::~turn() noexcept {
        if (_owner && _status == hv_status::ok)
            __atomic_fetch_and(&_owner->state()._turn_state, state_type::turn_stop, __ATOMIC_RELEASE);
    }

    domain::group_turn::group_turn(domain *owner, const detail::aperture_edit &membership, uint32_t cpu_mask) noexcept
        : _owner(owner) {
        if (!_owner) {
            _status = hv_status::ok;
            return;
        }
        auto &s = _owner->state();
        if (!membership.holds(&s._membership)) {
            _status = hv_status::busy;
            return;
        }
        if (cpu_mask == 0u || !s._borrower || s._closing || !s._initialized)
            return;
        for (uint32_t id = 0u; id < 32u; ++id) {
            if ((cpu_mask & (UINT32_C(1) << id)) == 0u)
                continue;
            if (id >= kMaxCpus || !s._attached[id] || !s._slots[id].occupied)
                return;
        }
        uint16_t idle = 0u;
        if (!__atomic_compare_exchange_n(&s._turn_state, &idle, state_type::turn_group_bit, false,
                                         __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            _status = hv_status::busy;
            return;
        }
        __atomic_store_n(&s._group_mask, cpu_mask, __ATOMIC_RELEASE);
        _status = hv_status::ok;
    }

    domain::group_turn::~group_turn() noexcept {
        if (_owner && _status == hv_status::ok) {
            __atomic_store_n(&_owner->state()._group_mask, 0u, __ATOMIC_RELEASE);
            __atomic_fetch_and(&_owner->state()._turn_state, state_type::turn_stop, __ATOMIC_RELEASE);
        }
    }

    void domain::request_turn_stop() noexcept {
        __atomic_fetch_or(&state()._turn_state, state_type::turn_stop, __ATOMIC_ACQ_REL);
    }

    bool domain::turn_stop_acknowledged() const noexcept {
        return __atomic_load_n(&state()._turn_state, __ATOMIC_ACQUIRE) == state_type::turn_stop;
    }

    bool domain::resume_turns() noexcept {
        uint16_t stopped = state_type::turn_stop;
        if (__atomic_compare_exchange_n(&state()._turn_state, &stopped, static_cast<uint16_t>(0u), false,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return true;
        return stopped == 0u;
    }

    bool domain::borrowed_by_locked(const void *borrower_token) const noexcept {
        return borrower_token != nullptr && state()._borrower == borrower_token;
    }

    bool domain::owns_member_locked(const vp &member) const noexcept {
        const auto &s = state();
        const auto id = member.vcpu_id();
        if (s._closing || !s._initialized || !s._borrower || member.owner_domain() != this ||
            id >= kMaxCpus || !s._attached[id])
            return false;
        const auto &slot = s._slots[id];
        return slot.occupied && static_cast<const void *>(&member) == static_cast<const void *>(slot.storage);
    }

    bool domain::admitted_member_locked(const vp &member) const noexcept {
        const auto &s = state();
        const uint16_t st = __atomic_load_n(&s._turn_state, __ATOMIC_ACQUIRE);
        if ((st & state_type::turn_group_bit) != 0u) {
            const uint32_t mask = __atomic_load_n(&s._group_mask, __ATOMIC_ACQUIRE);
            return member.vcpu_id() < 32u && (mask & (UINT32_C(1) << member.vcpu_id())) != 0u &&
                   owns_member_locked(member);
        }
        const uint32_t admitted = st & state_type::turn_member_mask;
        return member.vcpu_id() < kMaxCpus && admitted == member.vcpu_id() + 1u && owns_member_locked(member);
    }

    hv_status domain::run(vp &member, uint32_t pcpu_id, hv_exit &out) const noexcept {
        if (!admitted_member_locked(member))
            return hv_status::invalid_state;
        return member.run_on(pcpu_id, out);
    }

    hv_status domain::install_startup(vp &member, uint32_t pcpu_id, uint8_t vector) noexcept {
        if (!admitted_member_locked(member))
            return hv_status::invalid_state;
        const auto admitted = member.bind_for_run(pcpu_id);
        if (admitted != hv_status::ok)
            return admitted;
        bool rollback_failed = false;
        const auto st = member.install_startup_vector(vector, rollback_failed);
        // Only a pre-install bind refusal is retryable.
        return rollback_failed || st == hv_status::busy ? hv_status::hw_fault : st;
    }

    bool domain::bound_to_locked(const hv &owner) const noexcept {
        return state()._owner == &owner && !state()._closing && state()._initialized && state()._mem.bound_to(owner);
    }

    vp &domain::placed_cpu(void *storage) noexcept {
        return *__builtin_launder(reinterpret_cast<vp *>(storage));
    }

    vp *domain::cpu_locked(uint32_t id) noexcept {
        if (id >= kMaxCpus)
            return nullptr;
        auto &slot = state()._slots[id];
        return slot.occupied ? &placed_cpu(slot.storage) : nullptr;
    }

    hv_status domain::create_cpu_record(const hv &owner, slat &memory, uint32_t id, void *storage,
                                     uintptr_t &mem_id, bool &occupied) noexcept {
        if (!owner._ready || !owner._cpu_factory)
            return hv_status::invalid_state;
        if (!memory.bound_to(owner))
            return hv_status::invalid_arg;
        if (!memory.accepts_vcpu())
            return hv_status::invalid_state;
        if (occupied)
            return hv_status::busy;
        if (!memory.acquire_vcpu())
            return hv_status::no_memory;
        const bool memory_valid = memory.valid();
        const auto st = owner._cpu_factory(storage, id, memory_valid ? memory.root_token() : 0u,
                                           memory_valid, owner._host_ops);
        if (st != hv_status::ok) {
            memory.release_vcpu();
            return st;
        }
        mem_id = reinterpret_cast<uintptr_t>(&memory);
        occupied = true;
        return hv_status::ok;
    }

    hv_status domain::release_cpu_record(slat &memory, void *storage, uintptr_t &mem_id, bool &occupied) noexcept {
        if (!occupied)
            return hv_status::ok;
        if (mem_id != reinterpret_cast<uintptr_t>(&memory))
            return hv_status::invalid_arg;
        const auto st = placed_cpu(storage).destroy();
        if (st != hv_status::ok)
            return st;
        placed_cpu(storage)._domain = nullptr;
        placed_cpu(storage).~vp();
        occupied = false;
        mem_id = 0;
        memory.release_vcpu();
        return hv_status::ok;
    }

    hv_status domain::borrow_memory_locked(const void *borrower_token, const hv *expected_owner, slat_view &out,
                                           bool breakpoint_client) noexcept {
        out = {};
        if (!borrower_token)
            return hv_status::invalid_arg;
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
        state()._borrower = borrower_token;
        out = internal;
        out._mapping_owner = this;
        out._topology_owner = breakpoint_client ? this : nullptr;
        return hv_status::ok;
    }

    bool domain::return_memory_locked(const void *borrower_token) noexcept {
        if (!borrower_token || state()._borrower != borrower_token ||
            (__atomic_load_n(&state()._turn_state, __ATOMIC_ACQUIRE) & state_type::turn_member_mask))
            return false;
        for (bool attached : state()._attached)
            if (attached)
                return false;
        if (state()._breakpoint_client) {
            if (state()._mem.active_vcpus() != 0u)
                return false;
            detail::aperture_borrow bp_edit(state().breakpoint_gate());
            if (!bp_edit)
                return false;
            state().clear_breakpoints();
            state()._breakpoint_view = {};
            state()._breakpoint_client = false;
        }
        state()._mem.revoke_mmu();
        __atomic_store_n(&state()._turn_state, static_cast<uint16_t>(0u), __ATOMIC_RELEASE);
        state()._borrower = nullptr;
        return true;
    }

    bool domain::attach_cpu_locked(const void *borrower_token, uint32_t id, const vp &member) noexcept {
        if (!borrower_token || id >= kMaxCpus || state()._borrower != borrower_token || state()._closing ||
            cpu_locked(id) != &member || state()._attached[id])
            return false;
        state()._attached[id] = true;
        return true;
    }

    bool domain::detach_cpu_locked(const void *borrower_token, uint32_t id, const vp &member) noexcept {
        if (!borrower_token || id >= kMaxCpus || state()._borrower != borrower_token || cpu_locked(id) != &member ||
            !state()._attached[id] || member.io_pending())
            return false;
        state()._attached[id] = false;
        return true;
    }

    bool domain::sole_attached_locked(const void *borrower_token, uint32_t id, const vp &member) noexcept {
        return borrower_token != nullptr && state()._borrower == borrower_token && state()._initialized &&
               !state()._closing && state()._mem.active_vcpus() == 1u && id < kMaxCpus && state()._attached[id] &&
               cpu_locked(id) == &member;
    }

    hv_status hv::create_domain(syle::domain &domain, const hv_cpu_controls &controls) noexcept {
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

    hv_status domain::create_vp(uint32_t id) noexcept {
        if (id >= kMaxCpus)
            return hv_status::invalid_arg;
        detail::aperture_borrow membership(state()._membership);
        if (!membership)
            return hv_status::busy;
        if (!state()._owner || !bound_to_locked(*state()._owner))
            return hv_status::invalid_state;
        auto &slot = state()._slots[id];
        const auto created = create_cpu_record(*state()._owner, state()._mem, id, slot.storage, slot.mem_id, slot.occupied);
        if (created != hv_status::ok)
            return created;
        auto &member = placed_cpu(slot.storage);
        member._domain = this;
        const auto configured = member.set_controls(state()._controls);
        if (configured != hv_status::ok) {
            // A failed rollback retains the member for the ordinary drain path.
            // The new member is not attached yet. Do not re-enter destroy_vp
            // while this operation holds the membership guard.
            const auto rollback = release_cpu_record(state()._mem, slot.storage, slot.mem_id, slot.occupied);
            if (rollback != hv_status::ok) {
                state()._closing = true;
                return rollback;
            }
        }
        return configured;
    }

    hv_status domain::destroy_vp(uint32_t id) noexcept {
        if (id >= kMaxCpus)
            return hv_status::invalid_arg;
        detail::aperture_borrow membership(state()._membership);
        if (!membership || state()._attached[id])
            return hv_status::busy;
        auto &slot = state()._slots[id];
        return release_cpu_record(state()._mem, slot.storage, slot.mem_id, slot.occupied);
    }

    hv_status domain::close() noexcept {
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
        if (state()._policy_epoch) {
            state()._policy.release(state()._policy.ctx, state()._policy_epoch);
            state()._policy_epoch = 0;
            state()._policy = {};
        }
        state()._owner = nullptr;
        state()._controls = {};
        state()._initialized = state()._closing = state()._root_closed = false;
        return hv_status::ok;
    }

    detail::aperture_edit vp::hold_breakpoint_step(bool *enabled) const noexcept {
        const auto *domain = _domain && _domain->state()._breakpoint_client ? &_domain->state() : nullptr;
        if (enabled)
            *enabled = domain != nullptr;
        return detail::aperture_edit(domain ? &domain->breakpoint_gate() : nullptr);
    }

    hv_status vp::observe_breakpoint(hv_exit &ex, const detail::aperture_edit &edit) const noexcept {
        const auto *domain = _domain && _domain->state()._breakpoint_client ? &_domain->state() : nullptr;
        if (!domain || !edit.holds(&domain->breakpoint_gate()))
            return hv_status::invalid_state;
        return domain->observe_breakpoint(ex);
    }

    bool domain::breakpoint_platform_locked() const noexcept {
        return state()._owner && !state()._controls.enable_nested && state()._owner->vendor() == hv_vendor::intel_vmx;
    }

    hv_status domain::set_brkpt(uint64_t gpa, uint64_t size, uint64_t &out_id) noexcept {
        out_id = 0;
        if (!state_type::valid_breakpoint_range(gpa, size))
            return hv_status::invalid_arg;
        detail::aperture_borrow membership(state()._membership);
        if (!membership)
            return hv_status::busy;
        if (!state()._owner || !state()._borrower || !bound_to_locked(*state()._owner))
            return hv_status::invalid_state;
        if (!state()._breakpoint_client)
            return hv_status::unsupported;
        detail::aperture_borrow bp_edit(state().breakpoint_gate());
        if (!bp_edit)
            return hv_status::busy;
        if (!state()._breakpoint_view.ready())
            return hv_status::invalid_state;
        return state().arm_breakpoint(state()._breakpoint_view, gpa, size, out_id);
    }

    hv_status domain::rm_brkpt(uint64_t id) noexcept {
        if (!id)
            return hv_status::invalid_arg;
        detail::aperture_borrow membership(state()._membership);
        if (!membership)
            return hv_status::busy;
        if (!state()._borrower)
            return hv_status::invalid_state;
        if (!state()._breakpoint_client)
            return hv_status::unsupported;
        detail::aperture_borrow bp_edit(state().breakpoint_gate());
        if (!bp_edit)
            return hv_status::busy;
        return state().clear_breakpoint(id);
    }

}  // namespace syle
