#ifndef SYLE_CORE_VMM_HPP
#define SYLE_CORE_VMM_HPP

#include <hv/hv.hpp>
#include "vm/vm.hpp"
#include "vmm/devmgr.hpp"
#include "vmm/memmgr.hpp"

namespace syle {

    // Pure query on the registered backend context. Zero selects the boot default.
    using width_admission = bool (*)(const void *, unsigned requested) noexcept;

    /* Non-reentrant synchronous teardown hooks invoked strictly inside vmm::shutdown()
     * under the VMM transition guard before EMPTY is published. */
    struct memory_binding_hooks {
            const void *tag{};
            void *context{};
            void (*on_unbind)(void *) noexcept {};
            void (*on_destroy)(void *) noexcept {};
            syle::domain *domain{};
    };

    /* Stable single-VM management root. shutdown must succeed before destruction;
     * a failed close cannot be hidden by a destructor or forgotten C++ handle.
     * All VM and HV mutations are strictly gated by VMM phase and transition state. */
    class vmm final {
        public:
            explicit vmm(uint64_t bootstrap_manager = 1) noexcept;
            ~vmm() noexcept;
            vmm(const vmm &) = delete;
            vmm &operator=(const vmm &) = delete;
            vmm(vmm &&) = delete;
            vmm &operator=(vmm &&) = delete;

            [[nodiscard]] bool initialize(uint64_t owner, const guest_backend *, void *, const hv_instance_resources *,
                                          void *resource_context, width_admission admit = nullptr) noexcept;
            [[nodiscard]] int64_t enable() noexcept;
            [[nodiscard]] int64_t disable() noexcept;
            [[nodiscard]] int64_t shutdown() noexcept;
            [[nodiscard]] int64_t call(uint64_t owner, uint64_t operation, uint64_t handle, uint64_t argument) noexcept;
            [[nodiscard]] int64_t exit_manager() noexcept;
            [[nodiscard]] bool powered_off() const noexcept;
            // Snapshot only under the management guard after worker retirement.
            [[nodiscard]] uint64_t running_handle() const noexcept {
                return vm_operational() && _vm._state.state == SYLE_GUEST_RUNNING ? _vm._state.handle : 0;
            }
            [[nodiscard]] bool register_service(const hv_instance_service *, void *, const void **hv_identity) noexcept;


            [[nodiscard]] bool can_bind_memory(bool fresh) const noexcept;
            [[nodiscard]] void *memory_owner(const void *expected_tag) const noexcept {
                return expected_tag && _memory_hooks.tag == expected_tag ? _memory_hooks.context : nullptr;
            }
            [[nodiscard]] vmem *attach_memory(domain::slat_view, const void *machine, const hv_instance_service *,
                                              memory_binding_hooks, const void **provider) noexcept;
            [[nodiscard]] bool rebind_memory_service(const hv_instance_service *, const void *tag, void *context,
                                                     const void **provider) noexcept;
            [[nodiscard]] bool detach_memory(const void *tag) noexcept;

            /* Scoped component inspection and lifecycle (no raw mutable vm/hv escape hatch). */
            [[nodiscard]] vcpu *cpu(unsigned id) noexcept {
                return _vm.cpu(id);
            }

            [[nodiscard]] vcpu *create_cpu(unsigned id, vp &hw) noexcept {
                if (_manager_closed || _transitioning ||
                    (_phase != HV_INSTANCE_DISABLED && _phase != HV_INSTANCE_ENABLED))
                    return nullptr;
                return _vm.create_cpu(id, hw);
            }

            [[nodiscard]] bool destroy_cpu(unsigned id) noexcept {
                if (_manager_closed)
                    return false;
                const bool allowed_phase =
                    (_phase == HV_INSTANCE_DISABLED || _phase == HV_INSTANCE_ENABLED || _phase == HV_INSTANCE_DRAINING);
                if (!allowed_phase || (_transitioning && _phase != HV_INSTANCE_DRAINING))
                    return false;
                return _vm.destroy_cpu(id);
            }

            void tick_timers(uint64_t now_ns) noexcept {
                if (vm_operational())
                    _vm.tick_timers(now_ns);
            }

            [[nodiscard]] bool tick_timers() noexcept {
                uint64_t now = 0;
                if (!clock_now_ns(now))
                    return false;
                _vm.tick_timers(now);
                return true;
            }

            [[nodiscard]] vm::run_choice next_run_cpu() noexcept {
                return vm_operational() ? _vm.next_run_cpu() : vm::run_choice{};
            }

            void request_cpu_stop() noexcept { _vm.request_cpu_stop(); }
            [[nodiscard]] bool cpu_stop_acknowledged() const noexcept { return _vm.cpu_stop_acknowledged(); }

            [[nodiscard]] vm::run_result run_cpu(unsigned id, uint32_t pcpu_id, hv_exit &legacy_exit) noexcept {
                if (!vm_operational())
                    return {};
                return _vm.run(id, pcpu_id, legacy_exit);
            }

            [[nodiscard]] vm &guest_vm() noexcept { return _vm; }
            [[nodiscard]] bool operational() const noexcept { return vm_operational(); }

            [[nodiscard]] exit_act step_cpu(unsigned id, uint32_t pcpu_id, hv_exit &out_exit) noexcept {
                return run_cpu(id, pcpu_id, out_exit).action;
            }

            [[nodiscard]] vmem *memory() noexcept {
                return _vm.memory();
            }

            [[nodiscard]] const domain *owner_domain() const noexcept {
                return _memory_hooks.domain;
            }

            [[nodiscard]] const virq &irq() const noexcept {
                return _vm._irq;
            }

            [[nodiscard]] bool inject_msi(uint32_t dst_vcpu, uint8_t vec) noexcept {
                if (!vm_operational())
                    return false;
                auto *apic = _vm._irq.lapic(dst_vcpu);
                return apic && apic->inject(vec, vlapic::mode_fixed_edge);
            }

            [[nodiscard]] const vclock &clock() const noexcept {
                return _vm._clock;
            }

            [[nodiscard]] memmgr &mem() noexcept {
                return _memmgr;
            }

            [[nodiscard]] devmgr &dev() noexcept {
                return _devmgr;
            }

            [[nodiscard]] pt_bar_routes &guest_bar_routes() noexcept { return _vm.guest_bar_routes(); }

            [[nodiscard]] bus &bus_devs() noexcept {
                return _vm.devs();
            }

            [[nodiscard]] hv &arch() noexcept {
                return _hv;
            }

            /* Gated HV backend initialization/teardown with host_ops (enforces VMM phase & non-transitioning). */
            template <class Backend>
            [[nodiscard]] hv_status init_hv_backend(const host_ops &ops) noexcept {
                if (_manager_closed || _transitioning ||
                    (_phase != HV_INSTANCE_DISABLED && _phase != HV_INSTANCE_ENABLED))
                    return hv_status::invalid_state;
                return _hv.init_backend<Backend>(ops);
            }

            [[nodiscard]] hv_status shutdown_hv_backend() noexcept {
                if (_manager_closed || _transitioning ||
                    (_phase != HV_INSTANCE_DISABLED && _phase != HV_INSTANCE_ENABLED))
                    return hv_status::invalid_state;
                return _hv.shutdown_backend();
            }

            /* Gated VM host-ops, clock, device, and forward exit-dispatch binding/routing. */
            [[nodiscard]] bool bind_vm_host_ops(const vm_host_ops &ops) noexcept {
                return vm_operational() && _vm.bind_host_ops(ops);
            }

            [[nodiscard]] bool bind_clock(void *ctx, bool (*sample_ns)(void *, uint64_t *)) noexcept {
                return vm_operational() && _vm.bind_c_clock(ctx, sample_ns);
            }

            [[nodiscard]] bool bind_clock_sampler(vclock::sample_fn sampler, void *ctx,
                                                  bool freeze_on_pause = true) noexcept {
                return vm_operational() && _vm.bind_clock_sampler(sampler, ctx, freeze_on_pause);
            }

            [[nodiscard]] bool clock_now_ns(uint64_t &out) const noexcept {
                return !_manager_closed && _phase == HV_INSTANCE_ENABLED && _vm._state.state != SYLE_GUEST_EMPTY &&
                       _vm._clock.now_ns(out);
            }

            [[nodiscard]] bool unbind_devices() noexcept {
                return !_manager_closed && !_draining_devices && _vm.unbind_devices();
            }

        private:
            [[nodiscard]] bool vm_operational() const noexcept {
                return _phase == HV_INSTANCE_ENABLED && !_manager_closed && !_transitioning &&
                       _vm._state.state != SYLE_GUEST_EMPTY && _vm._state.state != SYLE_GUEST_QUARANTINED;
            }

            [[nodiscard]] int64_t disable_locked() noexcept;
            [[nodiscard]] bool drain_devices_clear() noexcept;
            [[nodiscard]] bool drain_memory_clear() noexcept;

            hv _hv{};
            memmgr _memmgr{};
            devmgr _devmgr{};
            memory_binding_hooks _memory_hooks{};
            vm _vm{};
            width_admission _admit_width{};
            hv_instance_phase _phase{HV_INSTANCE_EMPTY};
            bool _transitioning{};
            bool _draining_devices{};
            bool _manager_closed{};
    };

    /* One-time boot registration with the host VMM; returns its non-owning
     * pointer on success or nullptr if already registered/closed. */
    [[nodiscard]] vmm *register_machine(const guest_backend &backend, void *context,
                                        const hv_instance_resources &resources, void *resource_context,
                                        width_admission admit = nullptr) noexcept;

    [[nodiscard]] vmm *register_secondary(const guest_backend &backend, void *context,
                                          const hv_instance_resources &resources, void *resource_context,
                                          width_admission admit = nullptr) noexcept;

    // Execute each non-null step exactly once. A true return confirms all workers retired.
    // If a false return may leave a worker in flight, supply drain and keep the
    // host context resident until drain confirms retirement. Without drain the
    // executor must be synchronous even on failure.
    using management_step = bool (*)(void *) noexcept;
    [[nodiscard]] vmm *register_tertiary(const guest_backend &backend, void *context,
                                         const hv_instance_resources &resources, void *resource_context,
                                         width_admission admit = nullptr) noexcept;
    // steps[0..2] are resident until retirement. Dispatch each selected slot
    // once, including single-slot START/STEP. Unselected entries are null.
    using pool_executor = bool (*)(void *, unsigned mask, management_step, void **steps) noexcept;
    [[nodiscard]] bool register_pool_executor(pool_executor execute, void *context,
                                              bool (*drain)(void *) noexcept) noexcept;
    // A null primary dispatches a secondary-only START/STEP.
    using round_executor = bool (*)(void *, bool secondary_first, management_step, void *primary,
                                    void *secondary) noexcept;
    [[nodiscard]] bool register_round_executor(round_executor execute, void *context,
                                               bool (*drain)(void *) noexcept = nullptr) noexcept;

}  // namespace syle
#endif
