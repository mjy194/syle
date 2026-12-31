#include "vm.hpp"

#include "../support/busy_scope.hpp"

namespace syle {

    vm::~vm() noexcept {
        if (_run_gate.borrowed() || _aperture_gate.borrowed() || !_runtime.close() || _running ||
            _memory.get() || !_pt_bars.empty() || has_any_cpu() || !_bus.empty())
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
        if (!edit || _host_ops_bound || _running || _clock_binding)
            return false;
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
        if (!edit || _running || _clock_binding)
            return false;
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
        if (!edit || _running || _clock_binding)
            return false;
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
        detail::aperture_borrow membership(_domain ? &detail::domain_borrow_access::membership_gate(*_domain) : nullptr);
        if (!membership || _cpus[id].get() || _running)
            return nullptr;
        if (_domain != hw.owner_domain() || (_domain && detail::domain_borrow_access::cpu_locked(*_domain, id) != &hw))
            return nullptr;
        _irq.admit_cpu(id);
        auto &created = _cpus[id].construct(id, hw, _memory.get());
        if (!created.bind_vlapic(_irq.lapic(id)) ||
            (_domain && !detail::domain_borrow_access::attach_cpu_locked(*_domain, static_cast<const void *>(this), id, hw))) {
            _cpus[id].reset();
            _irq.remove_cpu(id);
            return nullptr;
        }
        created.set_platform_config(_platform);
        created.bind_ipi_sink({this, &vm::dispatch_ipi_thunk});
        apply_host_ops_to_cpu(created);
        return &created;
    }

    bool vm::set_platform_config(const vm_devices::plat_conf &cfg) noexcept {
        if (!cfg.valid() || !_bus.set_platform_config(cfg))
            return false;
        _platform = cfg;
        for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i)
            if (auto *c = cpu(i))
                c->set_platform_config(cfg);
        return true;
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
        return source.hw() && target && target->hw() &&
               detail::domain_borrow_access::borrowed_by_locked(domain, static_cast<const void *>(owner)) &&
               detail::domain_borrow_access::admitted_member_locked(domain, *source.hw()) &&
               detail::domain_borrow_access::owns_member_locked(domain, *target->hw()) &&
               target->deliver_ipi(mode, vec, true);
    }

    bool vm::destroy_cpu(unsigned id) noexcept {
        detail::aperture_borrow run_owner(_run_gate);
        if (!run_owner)
            return false;
        detail::aperture_edit edit(&_aperture_gate);
        if (!edit || id >= SYLE_GUEST_MAX_VCPUS)
            return false;
        detail::aperture_borrow membership(_domain ? &detail::domain_borrow_access::membership_gate(*_domain) : nullptr);
        if (!membership || _running)
            return false;
        auto *current = _cpus[id].get();
        if (!current)
            return true;
        if (!current->quiescent())
            return false;
        if (_domain && !detail::domain_borrow_access::detach_cpu_locked(*_domain, static_cast<const void *>(this), id, *current->hw()))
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
        if (_route.ops->mmio_tx) {
            if (_route.ops->mmio_tx(_route.ctx, _gpa, _width, _write, staged) != io_status::ok)
                return false;
        } else if (!_route.ops->mmio(_route.ctx, _gpa, _width, _write, staged)) {
            return false;
        }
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
        detail::aperture_edit membership(&detail::domain_borrow_access::membership_gate(*_domain));
        if (!membership || member.owner_domain() != _domain)
            return static_mmio_status::unavailable;
        const auto id = member.vcpu_id();
        const auto *running = cpu(id);
        auto *mem = memory();
        if (!running || running->hw() != &member ||
            !detail::domain_borrow_access::sole_attached_locked(*_domain, static_cast<const void *>(this), id, member) ||
            !mem)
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
        detail::aperture_edit membership(&detail::domain_borrow_access::membership_gate(*_domain));
        if (!membership)
            return {hv_status::busy};
        if (!detail::domain_borrow_access::borrowed_by_locked(*_domain, static_cast<const void *>(this)))
            return {hv_status::invalid_state};
        const detail::domain_borrow_access::turn selection(_domain, membership, domain::kMaxCpus);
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
        detail::aperture_edit membership(_domain ? &detail::domain_borrow_access::membership_gate(*_domain) : nullptr);
        const detail::domain_borrow_access::turn session(_domain, membership, id);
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
        detail::aperture_edit membership(_domain ? &detail::domain_borrow_access::membership_gate(*_domain) : nullptr);
        const detail::domain_borrow_access::turn session(_domain, membership, id);
        if (session.status() != hv_status::ok)
            return session.status();
        auto *current = cpu(id);
        if (!current || !current->hw())
            return hv_status::invalid_state;
        if (_domain &&
            (!detail::domain_borrow_access::borrowed_by_locked(*_domain, static_cast<const void *>(this)) ||
             !detail::domain_borrow_access::owns_member_locked(*_domain, *current->hw())))
            return hv_status::invalid_state;
        if (!current->quiescent() || current->hw()->nested_l2_active())
            return hv_status::busy;
        if (current->hw()->bound_pcpu() < 0)
            return hv_status::not_bound;
        return current->hw()->migrate_pcpu(target_pcpu);
    }

    vm::parallel_round::parallel_round(vm &owner, uint32_t cpu_mask) noexcept
        : _run_owner(owner._run_gate),
          _membership(_run_owner && owner._domain ? &detail::domain_borrow_access::membership_gate(*owner._domain) : nullptr),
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
            detail::domain_borrow_access::request_turn_stop(*_domain);
        for (unsigned id = 0; id < SYLE_GUEST_MAX_VCPUS; ++id)
            if (auto *current = cpu(id))
                current->request_stop();
    }

    bool vm::cpu_stop_acknowledged() const noexcept {
        if (_domain && !detail::domain_borrow_access::turn_stop_acknowledged(*_domain))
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
        detail::aperture_borrow membership(detail::domain_borrow_access::membership_gate(domain));
        if (!membership || _memory.get() || !machine || !_runtime.closed_and_drained())
            return false;
        for (const auto &cpu : _cpus)
            if (cpu.get())
                return false;
        domain::slat_view mmu{};
        if (detail::domain_borrow_access::borrow_memory_locked(domain, static_cast<const void *>(this), expected_owner,
                                                               mmu, breakpoint_client) != hv_status::ok)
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
        detail::aperture_borrow membership(_domain ? &detail::domain_borrow_access::membership_gate(*_domain) : nullptr);
        if (!membership)
            return false;
        auto *m = _memory.get();
        if (!m)
            return true;
        if (_running || !m->closed() || !_pt_bars.empty())
            return false;
        request_cpu_stop();
        if (!_runtime.close())
            return false;
        if (_domain && !detail::domain_borrow_access::return_memory_locked(*_domain, static_cast<const void *>(this)))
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

    void vm::reset_irq_topology() noexcept {
        _irq.reset();
        for (unsigned id = 0; id < SYLE_GUEST_MAX_VCPUS; ++id)
            if (cpu(id))
                _irq.admit_cpu(id);
    }

    vm::resume_status vm::resume_for_start() noexcept {
        if (_domain && !detail::domain_borrow_access::resume_turns(*_domain))
            return resume_status::busy;
        for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i) {
            auto *c = cpu(i);
            if (c && !c->resume()) {
                request_cpu_stop();
                return resume_status::failed;
            }
        }
        if (_clock.started() && _clock.paused() && !_clock.resume()) {
            request_cpu_stop();
            return resume_status::failed;
        }
        return resume_status::ok;
    }

    bool vm::any_cpu_stopped() const noexcept {
        for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i)
            if (const auto *c = cpu(i); c && c->stopped())
                return true;
        return false;
    }

    bool vm::pause_clock_for_stop() noexcept {
        request_cpu_stop();
        if (_clock.failed())
            return false;
        if (_clock.started() && !_clock.paused() && !_clock.pause())
            return false;
        return true;
    }

    bool vm::close_runtime_gate() noexcept {
        request_cpu_stop();
        return _runtime.close();
    }

    void vm::reset_after_release() noexcept {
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

    bool vm::try_close_devices() noexcept {
        if (!_bus.try_close_all() || !teardown_owned_devices())
            return false;
        _bus._tick_failed = false;
        return true;
    }

}  // namespace syle
