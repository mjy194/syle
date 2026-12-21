#include "hvmem.hpp"

#include <hv/hv.hpp>
#include <hv/hvcpu.hpp>
#include <new>
#include "backend/hv_backend.hpp"
#include "../support/aperture_gate.hpp"

namespace syle {

    hv_mmu hvm::memory_view::raw() const noexcept {
        return hv_mmu(_ctx, _ops, _valid, _token);
    }

    bool hvm::memory_view::bound() const noexcept {
        return raw().bound();
    }

    hv_mmu_rc hvm::memory_view::map(uint64_t gpa, uint64_t hpa, uint64_t sz, uint8_t perm, uint8_t mtype, bool large) noexcept {
        return raw().map(gpa, hpa, sz, perm, mtype, large);
    }

    hv_mmu_rc hvm::memory_view::unmap(uint64_t gpa, uint64_t sz) noexcept {
        return raw().unmap(gpa, sz);
    }

    hv_mmu_rc hvm::memory_view::prot(uint64_t gpa, uint64_t sz, uint8_t perm) noexcept {
        return raw().prot(gpa, sz, perm);
    }

    hv_mmu_rc hvm::memory_view::retype(uint64_t gpa, uint64_t sz, uint8_t mtype) noexcept {
        return raw().retype(gpa, sz, mtype);
    }

    hv_mmu_rc hvm::memory_view::xlate(uint64_t gpa, hv_mmu_map &out) const noexcept {
        return raw().xlate(gpa, out);
    }

    bool hvm::memory_view::can_edit() noexcept {
        return raw().can_edit();
    }

    bool hvm::memory_view::sync() noexcept {
        return raw().sync();
    }

    bool hvm::memory_view::pub() noexcept {
        return raw().pub();
    }

    bool hvm::memory_view::try_close() noexcept {
        return raw().try_close();
    }

    bool hvm::memory_view::ready() const noexcept {
        return raw().ready();
    }

    bool hvm::memory_view::failed() const noexcept {
        return raw().failed();
    }

    bool hvm::memory_view::closed() const noexcept {
        return raw().closed();
    }

    bool hvm::hvmem::bound_to(const hv &host) const noexcept {
        return valid() && host.is_ready() &&
               _owner_id == reinterpret_cast<uintptr_t>(&host) && _owner_epoch != 0 &&
               _owner_epoch == host.backend_epoch();
    }
    hvm::hvmem::~hvmem() noexcept {
        if (!closed())
            __builtin_trap();
    }

    hv_status hvm::hvmem::init(hv &host, uint16_t space_id) noexcept {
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

    hv_status hvm::hvmem::destroy(hv &host) noexcept {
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

    hv_status hvm::hvmem::map(uint64_t gpa, uint64_t hpa, uint64_t size, mem_perm perm) noexcept {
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

    hv_status hvm::hvmem::unmap(uint64_t gpa, uint64_t size) noexcept {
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

    hv_status hvm::hvmem::protect(uint64_t gpa, uint64_t size, mem_perm perm) noexcept {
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

    hv_status hvm::hvmem::flush() noexcept {
        if (_root_pa == 0 || _stage2_quarantined || _managed_slot != kInvalidManagedSlot)
            return hv_status::invalid_state;
        if (!_stage2.flush)
            return hv_status::unsupported;
        return _stage2.flush(_space_id, _root_token);
    }

    hv_status hvm::hvmem::acquire_managed(hv &host) noexcept {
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
                    mmu.managed_translate, mmu.managed_root_token, mmu.managed_accepts_vcpu, mmu.managed_close,
                    mmu.managed_release};
        _managed_slot = slot;
        _owner_id = reinterpret_cast<uintptr_t>(&host);
        _owner_epoch = epoch;
        return hv_status::ok;
    }

    hv_status hvm::hvmem::init_managed(unsigned phys_addr_bits, const stage2_table_ops &tables,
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

    hv_status hvm::hvmem::borrow_mmu(hv_mmu &out) noexcept {
        out = {};
        if (_managed_slot == kInvalidManagedSlot || _stage2_quarantined || !_managed.borrow)
            return hv_status::invalid_state;
        return _managed.borrow(_managed_slot, out);
    }

    void hvm::hvmem::revoke_mmu() noexcept {
        if (_managed_slot == kInvalidManagedSlot || !_managed.revoke)
            return;
        _managed.revoke(_managed_slot);
    }

    bool hvm::hvmem::can_edit() const noexcept {
        if (_managed_slot == kInvalidManagedSlot || _stage2_quarantined || !_managed.can_edit)
            return false;
        return _managed.can_edit(_managed_slot);
    }

    hv_mmu_rc hvm::hvmem::translate(uint64_t gpa, hv_mmu_map &out) const noexcept {
        if (_managed_slot == kInvalidManagedSlot || _stage2_quarantined || !_managed.translate)
            return hv_mmu_rc::inval;
        return _managed.translate(_managed_slot, gpa, out);
    }

    hv_status hvm::hvmem::close_managed() noexcept {
        if (_managed_slot == kInvalidManagedSlot || !_managed.close)
            return hv_status::invalid_state;
        if (_active_vcpus != 0)
            return hv_status::busy;
        return _managed.close(_managed_slot);
    }

    hv_status hvm::hvmem::release_managed(hv &host) noexcept {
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

    bool hvm::hvmem::closed() const noexcept {
        return _managed_slot == kInvalidManagedSlot && _root_pa == 0 && !_stage2_quarantined && _active_vcpus == 0;
    }

    struct hvm::state_type {
        mutable detail::aperture_gate _membership{};
        hv *_owner{};
        hv_cpu_controls _controls{};
        bool _initialized{};
        bool _closing{};
        bool _root_closed{};
        uint8_t _next_cpu{};
        // Low bits hold the admitted CPU id + 1 (or the selection turn).
        // STOP is sticky across retirement until management explicitly resumes.
        static constexpr uint16_t turn_member_mask = 0xffu, turn_group_bit = 0x4000u, turn_stop = 0x8000u;
        uint16_t _turn_state{};
        uint32_t _group_mask{};
        const vm *_borrower{};
        bool _attached[kMaxCpus]{};
        // Established before the first CPU and revoked only after the
        // last CPU is destroyed. CPU readers see a stable opt-in mode.
        bool _breakpoint_client{};
        hv_mmu _breakpoint_view{};
        // HVM owns both the watched ranges and their entry/topology gate.
        struct breakpoint_range {
            uint64_t gpa{}, size{}, id{};
        };
        mutable detail::aperture_gate _breakpoint_gate{};
        static constexpr unsigned kBreakpointCapacity = 16u;
        breakpoint_range _breakpoint_ranges[kBreakpointCapacity]{};
        uint64_t _last_breakpoint_id{};
        hvmem _mem{};
        struct cpu_record {
            alignas(detail::kHvmCpuBackingAlign) std::byte storage[detail::kHvmCpuBackingBytes]{};
            uintptr_t mem_id{};
            bool occupied{};
            bool startup_pending{};
            uint8_t startup_vector{};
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

    hvm::hvm() noexcept {
        static_assert(sizeof(state_type) <= sizeof(_state_storage) && alignof(state_type) <= 64);
        ::new (_state_storage) state_type{};
    }

    hvm::~hvm() noexcept {
        for (const auto &slot : state()._slots)
            if (slot.occupied)
                __builtin_trap();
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
        return detail::aperture_edit(_topology_owner ? &_topology_owner->state().breakpoint_gate() : nullptr);
    }

    bool hvm::memory_view::permits_mapping(const detail::aperture_edit &edit, uint64_t gpa,
                                            uint64_t size) const noexcept {
        const auto *policy = _topology_owner ? &_topology_owner->state() : nullptr;
        return edit.holds(policy ? &policy->breakpoint_gate() : nullptr) &&
               (!policy || !policy->overlaps_breakpoint(gpa, size));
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

    hvm::turn::turn(hvm *owner, const detail::aperture_edit &membership, uint32_t cpu_id) noexcept : _owner(owner) {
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

    hvm::turn::~turn() noexcept {
        if (_owner && _status == hv_status::ok)
            __atomic_fetch_and(&_owner->state()._turn_state, state_type::turn_stop, __ATOMIC_RELEASE);
    }

    hvm::group_turn::group_turn(hvm *owner, const detail::aperture_edit &membership, uint32_t cpu_mask) noexcept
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

    hvm::group_turn::~group_turn() noexcept {
        if (_owner && _status == hv_status::ok) {
            __atomic_store_n(&_owner->state()._group_mask, 0u, __ATOMIC_RELEASE);
            __atomic_fetch_and(&_owner->state()._turn_state, state_type::turn_stop, __ATOMIC_RELEASE);
        }
    }

    void hvm::request_turn_stop() noexcept {
        __atomic_fetch_or(&state()._turn_state, state_type::turn_stop, __ATOMIC_ACQ_REL);
    }

    bool hvm::turn_stop_acknowledged() const noexcept {
        return __atomic_load_n(&state()._turn_state, __ATOMIC_ACQUIRE) == state_type::turn_stop;
    }

    bool hvm::resume_turns() noexcept {
        uint16_t stopped = state_type::turn_stop;
        if (__atomic_compare_exchange_n(&state()._turn_state, &stopped, static_cast<uint16_t>(0u), false,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return true;
        return stopped == 0u;
    }

    hv_status hvm::pick_cpu(vm &owner, void (*prepare)(vm &) noexcept,
                            bool (*runnable)(const vm &, uint32_t) noexcept, uint32_t &out_id) noexcept {
        out_id = UINT32_MAX;
        auto &s = state();
        detail::aperture_edit membership(&s._membership);
        if (!membership)
            return hv_status::busy;
        if (s._borrower != &owner || !prepare || !runnable)
            return hv_status::invalid_state;
        const turn admission(this, membership, kMaxCpus);
        if (admission.status() != hv_status::ok)
            return admission.status();
        prepare(owner);
        // Preserve legacy STEP's parked fallback when every member is parked:
        // its normal no-entry turn still lets VM service the clock.
        uint32_t selected = UINT32_MAX;
        for (uint32_t i = 0; i < kMaxCpus; ++i) {
            const uint32_t id = (static_cast<uint32_t>(s._next_cpu) + i) % kMaxCpus;
            if (!s._attached[id] || !s._slots[id].occupied)
                continue;
            if (selected == UINT32_MAX)
                selected = id;
            if (s._slots[id].startup_pending || runnable(owner, id)) {
                selected = id;
                break;
            }
        }
        static_assert(kMaxCpus <= UINT8_MAX + 1u);
        if (selected == UINT32_MAX)
            return hv_status::not_bound;
        s._next_cpu = static_cast<uint8_t>((selected + 1u) % kMaxCpus);
        out_id = selected;
        return hv_status::ok;
    }

    bool hvm::owns_member_locked(const hvcpu &member) const noexcept {
        const auto &s = state();
        const auto id = member.vcpu_id();
        if (s._closing || !s._initialized || !s._borrower || member.domain() != this ||
            id >= kMaxCpus || !s._attached[id])
            return false;
        const auto &slot = s._slots[id];
        return slot.occupied && static_cast<const void *>(&member) == static_cast<const void *>(slot.storage);
    }

    bool hvm::admitted_member_locked(const hvcpu &member) const noexcept {
        const auto &s = state();
        const uint16_t st = __atomic_load_n(&s._turn_state, __ATOMIC_ACQUIRE);
        if ((st & state_type::turn_group_bit) != 0u) {
            const uint32_t mask = __atomic_load_n(&s._group_mask, __ATOMIC_ACQUIRE);
            return member.vcpu_id() < kMaxCpus && (mask & (UINT32_C(1) << member.vcpu_id())) != 0u &&
                   owns_member_locked(member);
        }
        const uint32_t admitted = st & state_type::turn_member_mask;
        return member.vcpu_id() < kMaxCpus && admitted == member.vcpu_id() + 1u && owns_member_locked(member);
    }

    hv_status hvm::run(hvcpu &member, uint32_t pcpu_id, hv_exit &out) const noexcept {
        if (!admitted_member_locked(member) || state()._slots[member.vcpu_id()].startup_pending)
            return hv_status::invalid_state;
        return member.run_on(pcpu_id, out);
    }

    bool hvm::route_ipi(vm &owner, const hvcpu &source, uint32_t target_id, hv_ipi_mode mode, uint8_t vector,
                        bool (*deliver)(vm &, const hvcpu &, hv_ipi_mode, uint8_t) noexcept) noexcept {
        auto &s = state();
        // The sender already holds the shared membership permit for this
        // entire turn. No second try-lock can decline a valid ICR request.
        if (!admitted_member_locked(source) || s._borrower != &owner || !deliver ||
            target_id >= kMaxCpus || !s._attached[target_id])
            return false;
        auto *target = cpu_locked(target_id);
        if (!target || !owns_member_locked(*target))
            return false;
        auto &slot = s._slots[target_id];
        switch (mode) {
            case hv_ipi_mode::fixed:
                return deliver(owner, *target, mode, vector);
            case hv_ipi_mode::init:
                if (!deliver(owner, *target, mode, vector))
                    return false;
                slot.startup_pending = false;
                return true;
            case hv_ipi_mode::startup:
                if (slot.startup_pending || !deliver(owner, *target, mode, vector))
                    return false;
                slot.startup_vector = vector;
                slot.startup_pending = true;
                return true;
        }
        return false;
    }

    hv_status hvm::deliver_startup(hvcpu &member, uint32_t pcpu_id, bool &delivered, uint8_t &vector) noexcept {
        delivered = false;
        auto &s = state();
        if (!admitted_member_locked(member))
            return hv_status::invalid_state;
        auto &slot = s._slots[member.vcpu_id()];
        if (!slot.startup_pending)
            return hv_status::ok;

        const auto admitted = member.bind_for_run(pcpu_id);
        if (admitted != hv_status::ok)
            return admitted;
        // Physical dispatch was resolved before this target turn. Never
        // touch a remote core's VMCS from the sender's ICR-exit handler.
        const auto pending_vector = slot.startup_vector;
        bool rollback_failed = false;
        const auto st = member.install_startup_vector(pending_vector, rollback_failed);
        // A failed hardware startup attempt cannot be blindly replayed.
        slot.startup_pending = false;
        if (st != hv_status::ok)
            return rollback_failed || st == hv_status::busy ? hv_status::hw_fault : st;
        vector = pending_vector;
        delivered = true;
        return hv_status::ok;
    }

    bool hvm::has_startup_pending(uint32_t id) const noexcept {
        if (id >= kMaxCpus)
            return false;
        const auto &s = state();
        return s._attached[id] && s._slots[id].occupied &&
               __atomic_load_n(&s._slots[id].startup_pending, __ATOMIC_ACQUIRE);
    }

    bool hvm::bound_to_locked(const hv &owner) const noexcept {
        return state()._owner == &owner && !state()._closing && state()._initialized && state()._mem.bound_to(owner);
    }

    hvcpu &hvm::placed_cpu(void *storage) noexcept {
        return *__builtin_launder(reinterpret_cast<hvcpu *>(storage));
    }

    hvcpu *hvm::cpu_locked(uint32_t id) noexcept {
        if (id >= kMaxCpus)
            return nullptr;
        auto &slot = state()._slots[id];
        return slot.occupied ? &placed_cpu(slot.storage) : nullptr;
    }

    hv_status hvm::create_cpu_record(const hv &owner, hvmem &memory, uint32_t id, void *storage,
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

    hv_status hvm::release_cpu_record(hvmem &memory, void *storage, uintptr_t &mem_id, bool &occupied) noexcept {
        if (!occupied)
            return hv_status::ok;
        if (mem_id != reinterpret_cast<uintptr_t>(&memory))
            return hv_status::invalid_arg;
        const auto st = placed_cpu(storage).destroy();
        if (st != hv_status::ok)
            return st;
        occupied = false;
        mem_id = 0;
        memory.release_vcpu();
        return hv_status::ok;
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
        if (state()._borrower != &holder ||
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
        state()._next_cpu = 0u;
        __atomic_store_n(&state()._turn_state, static_cast<uint16_t>(0u), __ATOMIC_RELEASE);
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
        state()._slots[id].startup_pending = false;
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
        const auto created = create_cpu_record(*state()._owner, state()._mem, id, slot.storage, slot.mem_id, slot.occupied);
        if (created != hv_status::ok)
            return created;
        auto &member = placed_cpu(slot.storage);
        member._domain = this;
        const auto configured = member.set_controls(state()._controls);
        if (configured != hv_status::ok) {
            // A failed rollback retains the member for the ordinary drain path.
            // The new member is not attached yet. Do not re-enter destroy_cpu
            // while this operation holds the membership guard.
            const auto rollback = release_cpu_record(state()._mem, slot.storage, slot.mem_id, slot.occupied);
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
        auto &slot = state()._slots[id];
        return release_cpu_record(state()._mem, slot.storage, slot.mem_id, slot.occupied);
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

    detail::aperture_edit hvcpu::hold_breakpoint_step(bool *enabled) const noexcept {
        const auto *domain = _domain && _domain->state()._breakpoint_client ? &_domain->state() : nullptr;
        if (enabled)
            *enabled = domain != nullptr;
        return detail::aperture_edit(domain ? &domain->breakpoint_gate() : nullptr);
    }

    hv_status hvcpu::observe_breakpoint(hv_exit &ex, const detail::aperture_edit &edit) const noexcept {
        const auto *domain = _domain && _domain->state()._breakpoint_client ? &_domain->state() : nullptr;
        if (!domain || !edit.holds(&domain->breakpoint_gate()))
            return hv_status::invalid_state;
        return domain->observe_breakpoint(ex);
    }

    bool hvm::breakpoint_platform_locked() const noexcept {
        return state()._owner && !state()._controls.enable_nested && state()._owner->vendor() == hv_vendor::intel_vmx;
    }

    hv_status hvm::set_brkpt(uint64_t gpa, uint64_t size, uint64_t &out_id) noexcept {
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

    hv_status hvm::rm_brkpt(uint64_t id) noexcept {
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
