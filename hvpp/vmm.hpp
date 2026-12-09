#ifndef SYLE_CORE_VMM_HPP
#define SYLE_CORE_VMM_HPP

#include "hv/hv.hpp"
#include "mach/firmware_mem_binding.hpp"
#include "support/object_slot.hpp"
#include "vm/vm.hpp"
#include "vmm/cpu_close.hpp"
#include "vmm/devmgr.hpp"
#include "vmm/memmgr.hpp"

namespace syle {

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
                                          void *resource_context) noexcept;
            [[nodiscard]] int64_t enable() noexcept;
            [[nodiscard]] int64_t disable() noexcept;
            [[nodiscard]] int64_t shutdown() noexcept;
            [[nodiscard]] int64_t call(uint64_t owner, uint64_t operation, uint64_t handle, uint64_t argument) noexcept;
            [[nodiscard]] int64_t exit_manager() noexcept;
            [[nodiscard]] bool powered_off() const noexcept;
            [[nodiscard]] bool register_service(const hv_instance_service *, void *, const void **hv_identity) noexcept;

            [[nodiscard]] bool bind_cpu(unsigned, lvs_state *) noexcept;
            [[nodiscard]] bool close_cpu(unsigned, lvs_state *) noexcept;
            [[nodiscard]] bool bind_memory(firmware_memory *, const fwm_cpp_lifecycle_ops *) noexcept;
            [[nodiscard]] mach::firmware_mem_binding *find_memory(const firmware_memory *) noexcept;

            /* Scoped component inspection (no raw mutable vm/hv escape hatch). */
            [[nodiscard]] vcpu *cpu(unsigned id) noexcept {
                return _vm.cpu(id);
            }

            [[nodiscard]] vmem *memory() noexcept {
                return _vm.memory();
            }

            [[nodiscard]] const virq &irq() const noexcept {
                return _vm._irq;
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

            [[nodiscard]] hv &arch() noexcept {
                return _hv;
            }

            /* Gated physical lane access (enforces VMM phase & non-transitioning). */
            [[nodiscard]] bool bind_lane_access(uint32_t count, const syle_host_lane_access &access) noexcept {
                return !_manager_closed && !_transitioning &&
                       (_phase == HV_INSTANCE_DISABLED || _phase == HV_INSTANCE_ENABLED) &&
                       _hv.lanes().bind_access(count, access);
            }

            [[nodiscard]] bool read_lane(host_lane_id lane, uint32_t field, uint64_t &out) const noexcept {
                return !_manager_closed && !_transitioning &&
                       (_phase == HV_INSTANCE_DISABLED || _phase == HV_INSTANCE_ENABLED) &&
                       _hv.lanes().read(lane, field, out);
            }

            [[nodiscard]] bool write_lane(host_lane_id lane, uint32_t field, uint64_t value) noexcept {
                return !_manager_closed && !_transitioning &&
                       (_phase == HV_INSTANCE_DISABLED || _phase == HV_INSTANCE_ENABLED) &&
                       _hv.lanes().write(lane, field, value);
            }

            /* Gated VM clock, device, and forward exit-dispatch binding/routing. */
            [[nodiscard]] bool bind_clock(void *ctx, bool (*sample_ns)(void *, uint64_t *)) noexcept {
                return vm_operational() && _vm.bind_c_clock(ctx, sample_ns);
            }

            [[nodiscard]] bool bind_clock_sampler(vclock::sample_fn sampler, void *ctx,
                                                  bool freeze_on_pause = true) noexcept {
                return vm_operational() && _vm._clock.bind(sampler, ctx, freeze_on_pause) && _vm._clock.start();
            }

            [[nodiscard]] bool clock_now_ns(uint64_t &out) const noexcept {
                return !_manager_closed && _phase == HV_INSTANCE_ENABLED && _vm._state.state != SYLE_GUEST_EMPTY &&
                       _vm._clock.now_ns(out);
            }

            [[nodiscard]] vm_device_state *create_devices() noexcept {
                return vm_operational() ? _vm.create_devices() : nullptr;
            }

            [[nodiscard]] bool bind_devices(const syle_vm_device_bindings &devs,
                                            const syle_vm_irq_sink *sink) noexcept {
                return vm_operational() && _vm.emplace_devices(devs, sink);
            }

            [[nodiscard]] bool unbind_devices() noexcept {
                return !_manager_closed && !_draining_devices && _vm.unbind_devices();
            }

            [[nodiscard]] vm_devices::vdev *active_devices() noexcept {
                return vm_operational() ? _vm.devices() : nullptr;
            }

            [[nodiscard]] syle_vm_handle active_handle() noexcept {
                return vm_operational() && _vm.devices() ? _vm.runtime_handle() : syle_vm_handle{};
            }

            [[nodiscard]] bool bind_exit_handlers(const vm_exit_handlers &handlers) noexcept {
                return vm_operational() && _vm.bind_exit_handlers(handlers);
            }

            [[nodiscard]] vm_run_result run_cpus(uint64_t budget_slices, uint32_t cpu_count,
                                                 vm_scheduler::runnable_fn is_runnable, const cpu_run_binding *bindings,
                                                 void *ctx) noexcept {
                if (!vm_operational())
                    return {VM_ROUND_FAILED, 0};
                return _vm.run_cpus(budget_slices, cpu_count, is_runnable, bindings, ctx);
            }

            [[nodiscard]] bool bind_execution(const vm_run_ops &ops, uint64_t budget) noexcept {
                return !_manager_closed && (_phase == HV_INSTANCE_DISABLED || _phase == HV_INSTANCE_ENABLED) &&
                       _vm._state.context && ops.context && _vm.bind_execution(ops, budget);
            }

            [[nodiscard]] bool run(void *context, vm_run_result &result) noexcept {
                if (!vm_operational() || !_vm._run_budget || context != _vm._run_ops.context)
                    return false;
                result = _vm.run();
                return result.outcome != VM_ROUND_FAILED;
            }

        private:
            [[nodiscard]] bool vm_operational() const noexcept {
                return _phase == HV_INSTANCE_ENABLED && !_manager_closed && !_transitioning &&
                       _vm._state.state != SYLE_GUEST_EMPTY && _vm._state.state != SYLE_GUEST_QUARANTINED;
            }

            [[nodiscard]] bool drain_devices_clear() noexcept;
            [[nodiscard]] bool drain_memory_clear() noexcept;

            hv _hv{};
            memmgr _memmgr{};
            devmgr _devmgr{};
            detail::object_slot<mach::firmware_mem_binding> _memory;
            vm _vm{};
            hv_instance_phase _phase{HV_INSTANCE_EMPTY};
            bool _transitioning{};
            bool _draining_devices{};
            bool _manager_closed{};
    };

    /* One-time boot registration with the host VMM; returns its non-owning
     * pointer on success or nullptr if already registered/closed. */
    [[nodiscard]] vmm *register_machine(const guest_backend &backend, void *context,
                                        const hv_instance_resources &resources, void *resource_context) noexcept;

}  // namespace syle
#endif
