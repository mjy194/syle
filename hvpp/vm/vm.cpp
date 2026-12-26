#include "vm.hpp"

#include <limits.h>

#include "../support/busy_scope.hpp"

namespace syle {

    vm::~vm() noexcept {
        if (_run_gate.borrowed() || _aperture_gate.borrowed() || !_runtime.close() || _state.busy || _state.state != SYLE_GUEST_EMPTY ||
            _memory.get() || !_pt_bars.empty())
            __builtin_trap();
    }

    bool vm::sample_c_clock(void *raw, uint64_t &out_ns, uint64_t &out_epoch) noexcept {
        const auto *a = static_cast<const c_clock_adapter *>(raw);
        if (!a || !a->sample_ns)
            return false;
        uint64_t v = 0;
        if (!a->sample_ns(a->ctx, &v))
            return false;
        out_ns = v;
        out_epoch = 1;
        return true;
    }

    void vm::apply_host_ops_to_cpu(vcpu &vc) const noexcept {
        vc.clear_host_ops();
        if (!_host_ops_bound)
            return;
        vc.set_tsc_khz(_host_ops.clock.tsc_khz);
        vc.set_tsc_origin(_host_ops.clock.tsc_origin);
        vc.bind_guest_mem_sink({_host_ops.guest_mem.ctx, _host_ops.guest_mem.read_gva,
                                _host_ops.guest_mem.write_gva, _host_ops.guest_mem.prepare_write_gva});
    }

    bool vm::bind_host_ops(const vm_host_ops &ops) noexcept {
        detail::aperture_borrow run_owner(_run_gate);
        if (!run_owner)
            return false;
        detail::aperture_edit edit(&_aperture_gate);
        if (!edit || _host_ops_bound || _state.state == SYLE_GUEST_RUNNING || (_state.busy && !_preparing) ||
            _clock_binding)
            return false;
        detail::busy_scope busy(_state.busy);
        detail::busy_scope clock_guard(_clock_binding);
        if (ops.clock.sample_ns) {
            if (!_clock.bind(ops.clock.sample_ns, ops.clock.ctx, ops.clock.freeze_on_pause))
                return false;
            if (!_clock.start()) {
                _clock.reset();
                return false;
            }
        }
        _host_ops = ops;
        _host_ops_bound = true;
        for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i) {
            if (auto *vc = _cpus[i].get())
                apply_host_ops_to_cpu(*vc);
        }
        return true;
    }

    bool vm::bind_clock_sampler(vclock::sample_fn sampler, void *ctx, bool freeze_on_pause) noexcept {
        detail::aperture_borrow run_owner(_run_gate);
        if (!run_owner)
            return false;
        detail::aperture_edit edit(&_aperture_gate);
        if (!edit || _state.state == SYLE_GUEST_RUNNING || (_state.busy && !_preparing) || _clock_binding)
            return false;
        detail::busy_scope busy(_state.busy);
        detail::busy_scope clock_guard(_clock_binding);
        if (!_clock.bind(sampler, ctx, freeze_on_pause))
            return false;
        if (!_clock.start()) {
            _clock.reset();
            return false;
        }
        return true;
    }

    bool vm::bind_c_clock(void *ctx, bool (*sample_ns)(void *, uint64_t *)) noexcept {
        if (!sample_ns)
            return false;
        detail::aperture_borrow run_owner(_run_gate);
        if (!run_owner)
            return false;
        detail::aperture_edit edit(&_aperture_gate);
        if (!edit || _state.state == SYLE_GUEST_RUNNING || (_state.busy && !_preparing) || _clock_binding)
            return false;
        detail::busy_scope busy(_state.busy);
        detail::busy_scope clock_guard(_clock_binding);
        if (_clock.started()) {
            uint64_t now = 0;
            return _clock_adapter.ctx == ctx && _clock_adapter.sample_ns == sample_ns && _clock.now_ns(now);
        }
        const auto saved_adapter = _clock_adapter;
        _clock_adapter = {ctx, sample_ns};
        if (!_clock.bind(sample_c_clock, &_clock_adapter)) {
            _clock_adapter = saved_adapter;
            return false;
        }
        if (!_clock.start()) {
            _clock.reset();
            _clock_adapter = saved_adapter;
            return false;
        }
        return true;
    }

    bool vm::teardown_owned_devices() noexcept {
        return true;
    }

    vcpu *vm::create_cpu(unsigned id, vp &hw) noexcept {
        detail::aperture_borrow run_owner(_run_gate);
        if (!run_owner)
            return nullptr;
        detail::aperture_edit edit(&_aperture_gate);
        if (!edit || id >= SYLE_GUEST_MAX_VCPUS)
            return nullptr;
        detail::aperture_borrow membership(_domain ? &_domain->membership_gate() : nullptr);
        if (!membership || _cpus[id].get() || _state.state == SYLE_GUEST_RUNNING)
            return nullptr;
        if (_domain != hw.owner_domain() || (_domain && _domain->cpu_locked(id) != &hw))
            return nullptr;
        _irq.admit_cpu(id);
        auto &created = _cpus[id].construct(id, hw, _memory.get());
        if (!created.bind_vlapic(_irq.lapic(id)) || (_domain && !_domain->attach_cpu_locked(*this, id, hw))) {
            _cpus[id].reset();
            _irq.remove_cpu(id);
            return nullptr;
        }
        created.bind_ipi_sink({this, &vm::dispatch_ipi_thunk});
        apply_host_ops_to_cpu(created);
        return &created;
    }

    bool vm::dispatch_ipi_thunk(void *raw, const vcpu &source, uint32_t dest_id,
                                 hv_ipi_mode mode, uint8_t vec) noexcept {
        auto *owner = static_cast<vm *>(raw);
        if (!owner)
            return false;
        if (!owner->_domain) {
            auto *target = owner->cpu(dest_id);
            return target && target->deliver_ipi(mode, vec, false);
        }
        // The sending turn already pins membership; never reacquire it after ICR exit.
        auto &domain = *owner->_domain;
        auto *target = owner->cpu(dest_id);
        return source.hw() && target && target->hw() && domain.borrowed_by_locked(*owner) &&
               domain.admitted_member_locked(*source.hw()) && domain.owns_member_locked(*target->hw()) &&
               target->deliver_ipi(mode, vec, true);
    }

    bool vm::destroy_cpu(unsigned id) noexcept {
        detail::aperture_borrow run_owner(_run_gate);
        if (!run_owner)
            return false;
        detail::aperture_edit edit(&_aperture_gate);
        if (!edit || id >= SYLE_GUEST_MAX_VCPUS)
            return false;
        detail::aperture_borrow membership(_domain ? &_domain->membership_gate() : nullptr);
        if (!membership || _state.state == SYLE_GUEST_RUNNING)
            return false;
        auto *current = _cpus[id].get();
        if (!current)
            return true;
        if (!current->quiescent())
            return false;
        if (_domain && !_domain->detach_cpu_locked(*this, id, *current->hw()))
            return false;
        (void)current->bind_vlapic(nullptr);
        _cpus[id].reset();
        _irq.remove_cpu(id);
        return true;
    }

    bool vm::static_mmio_access::transfer(uint64_t &value) noexcept {
        if (_attempted)
            return false;
        _attempted = true;
        uint64_t staged = value;
        if (!_route.ops->mmio(_route.ctx, _gpa, _width, _write, staged))
            return false;
        value = staged;
        _success = true;
        return true;
    }

    vm::static_mmio_status vm::with_static_mmio(const vp &member, uint64_t gpa, uint8_t width, bool write, void *ctx,
                                                bool (*body)(void *, static_mmio_access &) noexcept) noexcept {
        if (!body || !width || width > 4096u - (gpa & 4095u))
            return static_mmio_status::unavailable;
        detail::aperture_borrow lease(_aperture_gate);
        if (!lease || !_domain)
            return static_mmio_status::unavailable;
        // Topology writers still need exclusive membership. The counted
        // lease here can coexist with the caller's already-admitted turn.
        detail::aperture_edit membership(&_domain->membership_gate());
        if (!membership || member.owner_domain() != _domain)
            return static_mmio_status::unavailable;
        const auto id = member.vcpu_id();
        const auto *running = cpu(id);
        auto *mem = memory();
        if (!running || running->hw() != &member ||
            !_domain->sole_attached_locked(*this, id, member) || !mem)
            return static_mmio_status::unavailable;
        const auto *route = _bus.static_mmio_route(gpa, width);
        if (!route || !mem->has_trapped_aperture(route->base, route->size, gpa))
            return static_mmio_status::unavailable;
        static_mmio_access access(*route, gpa, width, write);
        return body(ctx, access) && access._success ? static_mmio_status::ok : static_mmio_status::failed;
    }

    void vm::tick_timers(uint64_t now_ns) noexcept {
        for (unsigned id = 0; id < SYLE_GUEST_MAX_VCPUS; ++id)
            if (auto *current = cpu(id))
                current->tick_timer(now_ns);
    }

    vm::run_choice vm::next_run_cpu() noexcept {
        detail::aperture_borrow run_owner(_run_gate);
        if (!run_owner)
            return {hv_status::busy};
        if (!_domain)
            return {};
        detail::aperture_edit membership(&_domain->membership_gate());
        if (!membership)
            return {hv_status::busy};
        if (!_domain->borrowed_by_locked(*this))
            return {hv_status::invalid_state};
        const domain::turn selection(_domain, membership, domain::kMaxCpus);
        if (selection.status() != hv_status::ok)
            return {selection.status()};
        uint64_t now_ns{};
        if (_clock.started() && _clock.now_ns(now_ns))
            tick_timers(now_ns);
        auto id = _scheduler.pick_next(SYLE_GUEST_MAX_VCPUS, [](void *ctx, uint32_t i) noexcept {
            return static_cast<vm *>(ctx)->cpu_runnable(i);
        }, this);
        // A parked foreground turn still services the guest clock without entering hardware.
        if (id == vm_scheduler::invalid_cpu)
            id = _scheduler.pick_next(SYLE_GUEST_MAX_VCPUS, [](void *ctx, uint32_t i) noexcept {
                return static_cast<vm *>(ctx)->cpu(i) != nullptr;
            }, this);
        return {id == vm_scheduler::invalid_cpu ? hv_status::not_bound : hv_status::ok, id};
    }

    vm::run_result vm::run(unsigned id, uint32_t pcpu_id, hv_exit &legacy_exit) noexcept {
        legacy_exit = {};
        detail::aperture_borrow run_owner(_run_gate);
        if (!run_owner)
            return {id, exit_act::retry};
        auto *current = cpu(id);
        if (!current)
            return {};
        // The counted side of domain's topology gate pins all enrolled members.
        // Membership writers take its exclusive side, so no later run/ICR
        // phase has to retry after the guest consumed an interrupt or PIO.
        detail::aperture_edit membership(_domain ? &_domain->membership_gate() : nullptr);
        const domain::turn session(_domain, membership, id);
        if (session.status() == hv_status::busy)
            return {id, exit_act::retry};
        if (session.status() != hv_status::ok)
            return {id, exit_act::fault};
        return {id, current->step_on(pcpu_id, 0u, _bus, _irq, legacy_exit, _domain, &_clock)};
    }

    hv_status vm::migrate_cpu(unsigned id, uint32_t target_pcpu) noexcept {
        detail::aperture_borrow run_owner(_run_gate);
        if (!run_owner)
            return hv_status::busy;
        detail::aperture_edit membership(_domain ? &_domain->membership_gate() : nullptr);
        const domain::turn session(_domain, membership, id);
        if (session.status() != hv_status::ok)
            return session.status();
        auto *current = cpu(id);
        if (!current || !current->hw())
            return hv_status::invalid_state;
        if (_domain && (!_domain->borrowed_by_locked(*this) || !_domain->owns_member_locked(*current->hw())))
            return hv_status::invalid_state;
        if (!current->quiescent() || current->hw()->nested_l2_active())
            return hv_status::busy;
        if (current->hw()->bound_pcpu() < 0)
            return hv_status::not_bound;
        return current->hw()->migrate_pcpu(target_pcpu);
    }

    vm::parallel_round::parallel_round(vm &owner, uint32_t cpu_mask) noexcept
        : _run_owner(owner._run_gate),
          _membership(_run_owner && owner._domain ? &owner._domain->membership_gate() : nullptr),
          _group(_run_owner ? owner._domain : nullptr, _membership, cpu_mask),
          _mask(cpu_mask) {
        if (!_run_owner) {
            _status = hv_status::busy;
            return;
        }
        _status = _group.status();
    }

    vm::run_result vm::run_in_round(const parallel_round &round, unsigned id, uint32_t pcpu_id,
                                    hv_exit &legacy_exit, const vcpu::step_hooks &hooks) noexcept {
        legacy_exit = {};
        if (round.status() == hv_status::busy)
            return {id, exit_act::retry};
        if (round.status() != hv_status::ok || id >= 32u || (round.mask() & (UINT32_C(1) << id)) == 0u)
            return {id, exit_act::fault};
        auto *current = cpu(id);
        if (!current)
            return {};
        return {id, current->step_on(pcpu_id, 0u, _bus, _irq, legacy_exit, _domain, &_clock, &hooks)};
    }

    bool vm::cpu_runnable(uint32_t id) const noexcept {
        if (id >= SYLE_GUEST_MAX_VCPUS)
            return false;
        const auto *current = _cpus[id].get();
        if (!current)
            return false;
        if (_domain && current->startup_pending())
            return true;
        return !current->halted() || (!current->waiting_sipi() && _irq.has_pending(id));
    }

    void vm::request_cpu_stop() noexcept {
        if (_domain)
            _domain->request_turn_stop();
        for (unsigned id = 0; id < SYLE_GUEST_MAX_VCPUS; ++id)
            if (auto *current = cpu(id))
                current->request_stop();
    }

    bool vm::cpu_stop_acknowledged() const noexcept {
        if (_domain && !_domain->turn_stop_acknowledged())
            return false;
        if (_run_gate.borrowed())
            return false;
        for (const auto &slot : _cpus)
            if (const auto *current = slot.get(); current && !current->quiescent())
                return false;
        return true;
    }

    bool vm::bind_managed_memory(syle::domain &domain, const void *machine, const hv *expected_owner,
                                 bool breakpoint_client) noexcept {
        detail::aperture_borrow run_owner(_run_gate);
        if (!run_owner)
            return false;
        detail::aperture_edit edit(&_aperture_gate);
        if (!edit)
            return false;
        detail::aperture_borrow membership(domain.membership_gate());
        if (!membership || _memory.get() || !machine || !_runtime.closed_and_drained())
            return false;
        for (const auto &cpu : _cpus)
            if (cpu.get())
                return false;
        domain::slat_view mmu{};
        if (domain.borrow_memory_locked(*this, expected_owner, mmu, breakpoint_client) != hv_status::ok)
            return false;
        auto &mem = _memory.construct(mmu, _regions, 512, machine);
        mem._aperture = &_aperture_gate;
        _domain = &domain;
        return true;
    }

    bool vm::unbind_memory() noexcept {
        detail::aperture_borrow run_owner(_run_gate);
        if (!run_owner)
            return false;
        detail::aperture_edit edit(&_aperture_gate);
        if (!edit)
            return false;
        detail::aperture_borrow membership(_domain ? &_domain->membership_gate() : nullptr);
        if (!membership)
            return false;
        auto *m = _memory.get();
        if (!m)
            return true;
        if (_state.state == SYLE_GUEST_RUNNING || !m->closed() || !_pt_bars.empty())
            return false;
        request_cpu_stop();
        if (!_runtime.close())
            return false;
        if (_domain && !_domain->return_memory_locked(*this))
            return false;
        _memory.reset();
        _scheduler.reset();
        _domain = nullptr;
        return true;
    }

    bool vm::unbind_devices() noexcept {
        detail::aperture_edit edit(&_aperture_gate);
        if (!edit)
            return false;
        request_cpu_stop();
        if (!_runtime.close())
            return false;
        return teardown_owned_devices();
    }

    void vm::initialize(uint64_t manager, const guest_backend *backend, void *context) noexcept {
        _irq.reset();
        for (unsigned id = 0; id < SYLE_GUEST_MAX_VCPUS; ++id)
            if (cpu(id))
                _irq.admit_cpu(id);
        _state = {};
        _quarantine = quarantine_stage::none;
        _state.manager = manager;
        _state.context = context;
        if (backend && backend->prepare && backend->start && backend->stop && backend->release && manager) {
            _state.backend = *backend;
            _state.configured = true;
        }
    }

    int64_t vm::stop_locked(bool for_drain) noexcept {
        detail::aperture_edit edit(&_aperture_gate);
        if (!edit)
            return -SYLE_GUEST_EBUSY;
        if (_state.state == SYLE_GUEST_STOPPED)
            return 0;
        if (_state.state == SYLE_GUEST_QUARANTINED &&
            (_quarantine == quarantine_stage::drain_retry || _quarantine == quarantine_stage::release_retry ||
             _quarantine == quarantine_stage::teardown_retry))
            return 0;
        const bool was_terminal =
            (_state.state == SYLE_GUEST_QUARANTINED && _quarantine == quarantine_stage::terminal);
        if (_state.backend.stop(_state.context)) {
            _state.state = SYLE_GUEST_QUARANTINED;
            if (!was_terminal)
                _quarantine = quarantine_stage::stop_retry;
            return -SYLE_GUEST_EQUARANTINED;
        }
        request_cpu_stop();
        // A failed clock cannot resume or become STOPPED, but must not permanently
        // block resource cleanup on a subsequent drain/dispose path.
        if (_clock.failed()) {
            _state.state = SYLE_GUEST_QUARANTINED;
            _quarantine = quarantine_stage::drain_retry;
            return for_drain ? 0 : -SYLE_GUEST_EQUARANTINED;
        }
        if (_clock.started() && !_clock.paused() && !_clock.pause()) {
            _state.state = SYLE_GUEST_QUARANTINED;
            if (!was_terminal)
                _quarantine = _clock.failed() ? quarantine_stage::drain_retry : quarantine_stage::stop_retry;
            return -SYLE_GUEST_EQUARANTINED;
        }
        if (was_terminal) {
            // Backend and clock are stopped, but runtime gate drain is not yet confirmed.
            _quarantine = quarantine_stage::drain_retry;
            return 0;
        }
        _quarantine = quarantine_stage::none;
        _state.state = SYLE_GUEST_STOPPED;
        return 0;
    }

    int64_t vm::stop_for_drain() noexcept {
        if (_state.busy)
            return -SYLE_GUEST_EBUSY;
        detail::busy_scope busy(_state.busy);
        if (!_state.configured || _state.state == SYLE_GUEST_EMPTY)
            return 0;
        if (_state.state == SYLE_GUEST_RUNNING || _state.state == SYLE_GUEST_QUARANTINED)
            return stop_locked(true);
        return 0;
    }

    int64_t vm::quiesce_locked() noexcept {
        if (_state.state == SYLE_GUEST_QUARANTINED &&
            (_quarantine == quarantine_stage::release_retry || _quarantine == quarantine_stage::teardown_retry))
            return 0;
        request_cpu_stop();
        if (!_runtime.close()) {
            _state.state = SYLE_GUEST_QUARANTINED;
            if (_quarantine != quarantine_stage::drain_retry)
                _quarantine = quarantine_stage::terminal;
            return -SYLE_GUEST_EQUARANTINED;
        }
        if (_state.state == SYLE_GUEST_RUNNING ||
            (_state.state == SYLE_GUEST_QUARANTINED &&
             (_quarantine == quarantine_stage::stop_retry || _quarantine == quarantine_stage::terminal))) {
            if (_state.backend.stop(_state.context)) {
                _state.state = SYLE_GUEST_QUARANTINED;
                _quarantine = quarantine_stage::terminal;
                return -SYLE_GUEST_EQUARANTINED;
            }
            if (_clock.started() && !_clock.paused() && !_clock.failed() && !_clock.pause()) {
                _state.state = SYLE_GUEST_QUARANTINED;
                _quarantine = quarantine_stage::terminal;
                return -SYLE_GUEST_EQUARANTINED;
            }
        }
        // Runtime gate is now closed; never leave state as START-resumable STOPPED.
        _state.state = SYLE_GUEST_QUARANTINED;
        _quarantine = quarantine_stage::release_retry;
        return 0;
    }

    int64_t vm::dispose() noexcept {
        detail::aperture_edit edit(&_aperture_gate);
        if (!edit)
            return -SYLE_GUEST_EBUSY;
        const int64_t q = quiesce_locked();
        if (q)
            return q;
        if (_quarantine != quarantine_stage::teardown_retry) {
            if (_state.backend.release(_state.context) || !_pt_bars.empty()) {
                _state.state = SYLE_GUEST_QUARANTINED;
                _quarantine = quarantine_stage::release_retry;
                return -SYLE_GUEST_EQUARANTINED;
            }
            _scheduler.reset();
            _irq.clear_state();
            _clock.reset();
            _clock_adapter = {};
            _host_ops = {};
            _host_ops_bound = false;
            for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i) {
                if (auto *vc = _cpus[i].get()) {
                    vc->clear_host_ops();
                    vc->reset_timer();
                }
            }
        }
        if (!_bus.try_close_all() || !teardown_owned_devices()) {
            _state.state = SYLE_GUEST_QUARANTINED;
            _quarantine = quarantine_stage::teardown_retry;
            return -SYLE_GUEST_EQUARANTINED;
        }
        _bus._tick_failed = false;
        _quarantine = quarantine_stage::none;
        _state.state = SYLE_GUEST_EMPTY;
        _state.handle = 0;
        return 0;
    }

    int64_t vm::call_locked(uint64_t operation, uint64_t handle, uint64_t argument) noexcept {
        if (operation < SYLE_GUEST_CREATE || operation > SYLE_GUEST_CONSOLE_SPACE)
            return -SYLE_GUEST_EINVAL;
        if (operation == SYLE_GUEST_CREATE) {
            detail::aperture_edit edit(&_aperture_gate);
            if (!edit)
                return -SYLE_GUEST_EBUSY;
            if (!guest_control_create_arg_valid(handle, argument))
                return -SYLE_GUEST_EINVAL;
            if (!_state.configured)
                return -SYLE_GUEST_ENOTSUP;
            if (_state.state != SYLE_GUEST_EMPTY)
                return -SYLE_GUEST_EBUSY;
            if (_state.generation == INT64_MAX)
                return -SYLE_GUEST_EEXHAUSTED;
            _state.handle = ++_state.generation;
            _state.state = SYLE_GUEST_READY;
            int prep_rc = 0;
            {
                detail::busy_scope preparing(_preparing);
                prep_rc = _state.backend.prepare(_state.context, argument);
            }
            if (prep_rc) {
                _state.state = SYLE_GUEST_QUARANTINED;
                _quarantine = quarantine_stage::terminal;
                if (dispose())
                    return -SYLE_GUEST_EQUARANTINED;
                return -SYLE_GUEST_EBACKEND;
            }
            return static_cast<int64_t>(_state.handle);
        }
        if (operation == SYLE_GUEST_CONSOLE_SEND ? argument > 255 : argument != 0)
            return -SYLE_GUEST_EINVAL;
        if (!_state.configured)
            return -SYLE_GUEST_ENOTSUP;
        if (operation == SYLE_GUEST_REAP) {
            if (handle)
                return -SYLE_GUEST_EINVAL;
            return _state.state == SYLE_GUEST_EMPTY ? 0 : dispose();
        }
        if (!handle || handle != _state.handle || _state.state == SYLE_GUEST_EMPTY)
            return -SYLE_GUEST_ENOENT;
        if (operation == SYLE_GUEST_STATUS)
            return _state.state;
        if (operation == SYLE_GUEST_DESTROY)
            return dispose();
        if (_state.state == SYLE_GUEST_QUARANTINED) {
            if (operation == SYLE_GUEST_STOP && _quarantine == quarantine_stage::stop_retry && !_clock.failed())
                return stop_locked();
            return -SYLE_GUEST_EQUARANTINED;
        }
        if (operation == SYLE_GUEST_CONSOLE_SPACE) {
            if (_state.state != SYLE_GUEST_RUNNING)
                return -SYLE_GUEST_ESTATE;
            if (!_state.backend.console_space)
                return -SYLE_GUEST_ENOTSUP;
            int available = _state.backend.console_space(_state.context);
            return available > 16 ? -SYLE_GUEST_EBACKEND : available;
        }
        if (operation == SYLE_GUEST_CONSOLE_SEND)
            return _state.backend.console_send
                       ? _state.backend.console_send(_state.context, static_cast<uint8_t>(argument))
                       : -SYLE_GUEST_ENOTSUP;
        if (operation == SYLE_GUEST_CONSOLE_RECV)
            return _state.backend.console_recv ? _state.backend.console_recv(_state.context) : -SYLE_GUEST_ENOTSUP;
        if (operation == SYLE_GUEST_START || operation == SYLE_GUEST_STEP) {
            if (operation == SYLE_GUEST_STEP
                    ? _state.state != SYLE_GUEST_RUNNING
                    : (_state.state != SYLE_GUEST_READY && _state.state != SYLE_GUEST_STOPPED &&
                       _state.state != SYLE_GUEST_POWERED_OFF))
                return -SYLE_GUEST_ESTATE;
            if (operation == SYLE_GUEST_STEP) {
                for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i)
                    if (auto *c = cpu(i); c && c->stopped())
                        return -SYLE_GUEST_ESTATE;
            }
            if (operation == SYLE_GUEST_START) {
                if (_domain && !_domain->resume_turns())
                    return -SYLE_GUEST_EBUSY;
                for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i) {
                    auto *c = cpu(i);
                    if (c && !c->resume()) {
                        request_cpu_stop();
                        _state.state = SYLE_GUEST_QUARANTINED;
                        _quarantine = quarantine_stage::terminal;
                        return -SYLE_GUEST_EQUARANTINED;
                    }
                }
            }
            if (operation == SYLE_GUEST_START && _clock.started() && _clock.paused()) {
                if (!_clock.resume()) {
                    request_cpu_stop();
                    _state.state = SYLE_GUEST_QUARANTINED;
                    _quarantine = quarantine_stage::terminal;
                    return -SYLE_GUEST_EQUARANTINED;
                }
            }
            int result;
            {
                detail::busy_scope execution_callback(_backend_active);
                result = _state.backend.start(_state.context);
            }
            if (result == SYLE_GUEST_POWERED_OFF) {
                _state.state = SYLE_GUEST_POWERED_OFF;
                return result;
            }
            if (result) {
                _state.state = SYLE_GUEST_QUARANTINED;
                _quarantine = quarantine_stage::terminal;
                return -SYLE_GUEST_EBACKEND;
            }
            _state.state = SYLE_GUEST_RUNNING;
            return 0;
        }
        if (_state.state == SYLE_GUEST_STOPPED)
            return 0;
        if (_state.state != SYLE_GUEST_RUNNING)
            return -SYLE_GUEST_ESTATE;
        return stop_locked();
    }

    int64_t vm::call(uint64_t caller, uint64_t operation, uint64_t handle, uint64_t argument) noexcept {
        if (!caller || caller != _state.manager)
            return -SYLE_GUEST_EPERM;
        if (_state.busy)
            return -SYLE_GUEST_EBUSY;
        detail::busy_scope busy(_state.busy);
        return call_locked(operation, handle, argument);
    }

    int64_t vm::owner_exit(uint64_t caller) noexcept {
        detail::aperture_edit edit(&_aperture_gate);
        if (!edit)
            return -SYLE_GUEST_EBUSY;
        if (!caller || caller != _state.manager)
            return -SYLE_GUEST_EPERM;
        if (_state.busy)
            return -SYLE_GUEST_EBUSY;
        int64_t result;
        {
            detail::busy_scope busy(_state.busy);
            result = _state.state == SYLE_GUEST_EMPTY ? 0 : dispose();
        }
        if (!result)
            _state.manager = 0;
        return result;
    }

}  // namespace syle
