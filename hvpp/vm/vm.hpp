#ifndef SYLE_CORE_VM_HPP
#define SYLE_CORE_VM_HPP

#include "guest_control.h"
#include "bus_binding.hpp"
#include "../support/object_slot.hpp"
#include "../support/runtime_gate.hpp"
#include "devices/vdev.hpp"
#include "exit_dispatch.hpp"
#include "run.h"
#include "runtime_abi.h"
#include "scheduler.hpp"
#include "vclock.hpp"
#include "irq/virq.hpp"
#include "vcpu/vcpu.hpp"
#include "vmem/vmem.hpp"

namespace syle {

    class vmm;

    namespace vm_devices {
        class vdev;
    }

    /* The one VM admitted by this management backend. Owns lifecycle policy,
     * stable handle generation, virtual clock, scheduler, and resident vdev storage. */
    using slice_fn = slice_outcome (*)(void *ctx, uint32_t cpu_id) noexcept;

    /* Resident entry bindings. Caller pins each executor and excludes management
     * for the full run; hardware entry selection belongs to the bound executor. */
    struct cpu_run_binding {
            const lvs_ops *ops{};
            vcpu::executor execute{};
            void *context{};
            uint32_t owner_cpu{UINT32_MAX};
    };

    class vm final {
        public:
            vm() noexcept = default;
            ~vm() noexcept;
            vm(const vm &) = delete;
            vm &operator=(const vm &) = delete;
            vm(vm &&) = delete;
            vm &operator=(vm &&) = delete;

            [[nodiscard]] int64_t call(uint64_t caller, uint64_t operation, uint64_t handle,
                                       uint64_t argument) noexcept;
            [[nodiscard]] int64_t owner_exit(uint64_t caller) noexcept;

            // Component views require an active runtime borrow or serialized management ownership.
            [[nodiscard]] vcpu *cpu(unsigned id) noexcept {
                return id < SYLE_GUEST_MAX_VCPUS ? _cpus[id].get() : nullptr;
            }

            [[nodiscard]] bool bind_memory(hv::mmu mmu, const void *machine) noexcept {
                if (_memory.get() || !mmu.bound() || !machine || _step_tx.is_busy() || !_runtime.closed_and_drained())
                    return false;
                _memory.construct(mmu, _regions, 512, machine);
                return true;
            }

            [[nodiscard]] bool unbind_memory() noexcept;

            [[nodiscard]] vmem *memory() noexcept {
                return _memory.get();
            }

            [[nodiscard]] const vmem *memory() const noexcept {
                return _memory.get();
            }

            [[nodiscard]] virq &irq() noexcept {
                return _irq;
            }

            [[nodiscard]] const virq &irq() const noexcept {
                return _irq;
            }

            [[nodiscard]] vclock &clock() noexcept {
                return _clock;
            }

            [[nodiscard]] vm_devices::vdev *devices() noexcept {
                return _devices;
            }

            /* Bind and start the VM's monotonic clock from a C host sampler (per-VM, zero globals). */
            [[nodiscard]] bool bind_c_clock(void *ctx, bool (*sample_ns)(void *, uint64_t *)) noexcept;

            // Management serializes construction; publish only a fully bound device collection.
            [[nodiscard]] vm_device_state *create_devices() noexcept {
                return install_devices({}, nullptr, true) ? &_devices->state() : nullptr;
            }

            [[nodiscard]] bool emplace_devices(const syle_vm_device_bindings &devs,
                                               const syle_vm_irq_sink *sink) noexcept {
                return install_devices(devs, sink, false);
            }

            [[nodiscard]] bool unbind_devices() noexcept;

            syle_vm_handle runtime_handle() noexcept {
                return {this, _runtime.generation()};
            }

            bool acquire_runtime(uint64_t generation) noexcept {
                return _runtime.acquire(generation);
            }

            void release_runtime() noexcept {
                _runtime.release();
            }

            bus &dev_bus() noexcept { return _bus; }
            [[nodiscard]] bus &devs() noexcept { return _bus; }
            [[nodiscard]] bool run_round() noexcept;
            [[nodiscard]] bool send_ipi(uint32_t src, const ipi_req &req) noexcept;
            [[nodiscard]] bool stop() noexcept;
            bool running() const noexcept;

            // Native/BSP/AP adapters supply the retired exit receipt, not raw decoded guesses.
            [[nodiscard]] vm_exit_action dispatch_cpu_exit(uint64_t generation, const vm_exit_info &) noexcept;

            [[nodiscard]] vm_scheduler &scheduler() noexcept {
                return _scheduler;
            }

            [[nodiscard]] bool bind_execution(const vm_run_ops &, uint64_t budget) noexcept;

            // Requires a resident device collection, including an empty machine profile.
            [[nodiscard]] vm_run_result run() noexcept {
                detail::runtime_reference reference(_runtime);
                if (!reference)
                    return {VM_ROUND_FAILED, 0};
                return drive(_run_ops, _run_budget, &_runtime);
            }

            [[nodiscard]] exit_dispatcher &dispatcher() noexcept {
                return _dispatcher;
            }

            [[nodiscard]] bool bind_exits_checked(uint64_t generation, const vm_exit_handlers &handlers) noexcept;
            [[nodiscard]] bool handle_pio_exit(uint64_t generation, uint32_t cpu_id, uint64_t rip,
                                               uint64_t qualification, uint32_t insn_len, uint8_t cpl,
                                               uint32_t exit_reason, uint64_t &rax, uint64_t rdx,
                                               uint64_t vm_now_ticks, uint64_t guest_rflags, void *rip_ctx,
                                               bool (*commit_rip)(void *, uint64_t)) noexcept;
            [[nodiscard]] bool handle_mmio_exit(uint64_t generation, uint32_t cpu_id, uint64_t gpa, unsigned width,
                                                bool write, uint64_t &value, uint64_t vm_now_100ns, void *commit_ctx,
                                                bool (*commit_insn)(void *, uint64_t)) noexcept;

            [[nodiscard]] bool bind_exit_handlers(const vm_exit_handlers &handlers) noexcept {
                if (!_dispatcher.bind(handlers))
                    return false;
                _bus._exit_dispatch = &_dispatcher;
                return true;
            }

            [[nodiscard]] vm_exit_action dispatch_exit(const vm_exit_info &info) noexcept {
                detail::runtime_reference reference(_runtime);
                return reference ? _dispatcher.dispatch(info) : VM_EXIT_FAULT;
            }

            // Holds runtime admission through selection and execution; close prevents the next slice.
            [[nodiscard]] vm_run_result step(uint64_t budget_slices, uint32_t cpu_count,
                                             vm_scheduler::runnable_fn is_runnable, slice_fn run_slice,
                                             void *ctx) noexcept;

            [[nodiscard]] bool repeat(uint64_t generation, uint32_t limit, vm_run_slice_fn slice,
                                      void *context) noexcept;

            [[nodiscard]] bool execute_entry(uint64_t generation, const vm_entry_ops &) noexcept;

            [[nodiscard]] bool burst(uint64_t generation, const vm_burst_ops &ops, uint32_t limit, uint64_t &observed,
                                     uint64_t &consumed) noexcept;

            // The outer run owns CPU bindings until every pinned executor has joined.
            [[nodiscard]] vcpu_run_result enter_cpu(uint64_t generation, uint32_t id, uint32_t owner_cpu,
                                                    lvs_state *bank, const lvs_ops *ops,
                                                    vcpu::executor execute = nullptr,
                                                    void *context = nullptr) noexcept {
                detail::runtime_reference reference(_runtime, generation);
                if (!reference || !_step_tx.is_busy() || _step_tx.is_failed())
                    return {};
                auto *target = cpu(id);
                if (!target || !target->owns(bank))
                    return {};
                return target->run_exit(owner_cpu, ops, execute, context);
            }

            /* Scheduler -> owned vCPU -> captured exit -> VM dispatcher. */
            [[nodiscard]] vm_run_result run_cpus(uint64_t budget_slices, uint32_t cpu_count,
                                                 vm_scheduler::runnable_fn is_runnable, const cpu_run_binding *bindings,
                                                 void *ctx) noexcept {
                if (!is_runnable || !bindings || !_dispatcher.bound() || _dispatcher.failed())
                    return {VM_ROUND_FAILED, 0};

                detail::runtime_reference reference(_runtime);
                if (!reference)
                    return {VM_ROUND_FAILED, 0};

                struct execution {
                        vm *self;
                        vm_scheduler::runnable_fn runnable;
                        const cpu_run_binding *bindings;
                        void *context;
                } execution{this, is_runnable, bindings, ctx};

                auto runnable = [](void *raw, uint32_t id) noexcept {
                    const auto &e = *static_cast<struct execution *>(raw);
                    return e.runnable(e.context, id);
                };
                auto run_slice = [](void *raw, uint32_t id) noexcept {
                    auto &e = *static_cast<struct execution *>(raw);
                    auto *cpu = e.self->cpu(id);
                    const auto &binding = e.bindings[id];
                    if (!e.self->_runtime.accepting() || !cpu || !binding.ops || binding.owner_cpu == UINT32_MAX)
                        return slice_outcome::faulted;
                    const auto result = cpu->run_exit(binding.owner_cpu, binding.ops, binding.execute, binding.context);
                    if (result.status != LVS_EXIT)
                        return slice_outcome::faulted;
                    const auto action = e.self->_dispatcher.dispatch(result.exit);
                    return e.self->_runtime.accepting() ? exit_dispatcher::to_slice_outcome(action)
                                                        : slice_outcome::faulted;
                };
                auto result = step(budget_slices, cpu_count, runnable, run_slice, &execution);
                if (!_runtime.accepting())
                    result.outcome = VM_ROUND_FAILED;
                return result;
            }

        private:
            friend class vmm;

            enum class quarantine_stage : uint8_t {
                none = 0,
                stop_retry,
                drain_retry,
                release_retry,
                teardown_retry,
                terminal,
            };

            struct c_clock_adapter {
                    void *ctx{};
                    bool (*sample_ns)(void *, uint64_t *){};
            };

            static bool sample_c_clock(void *raw, uint64_t &out_ns, uint64_t &out_epoch) noexcept;
            bool teardown_owned_devices() noexcept;
            [[nodiscard]] int64_t stop_locked(bool for_drain = false) noexcept;
            [[nodiscard]] int64_t stop_for_drain() noexcept;
            [[nodiscard]] int64_t quiesce_locked() noexcept;

            bool install_devices(const syle_vm_device_bindings &devs, const syle_vm_irq_sink *sink,
                                 bool owned) noexcept {
                if (_devices)
                    return false;
                _irq_sink = sink ? *sink : syle_vm_irq_sink{};
                vm_devices::irq_sink callbacks{};
                callbacks.ctx = &_irq_sink;
                if (_irq_sink.raise_irq)
                    callbacks.raise_irq = [](void *raw, uint32_t irq, bool level) noexcept {
                        auto &s = *static_cast<syle_vm_irq_sink *>(raw);
                        s.raise_irq(s.ctx, irq, level);
                    };
                if (_irq_sink.request_reset)
                    callbacks.request_reset = [](void *raw) noexcept {
                        auto &s = *static_cast<syle_vm_irq_sink *>(raw);
                        s.request_reset(s.ctx);
                    };
                if (_irq_sink.request_poweroff)
                    callbacks.request_poweroff = [](void *raw) noexcept {
                        auto &s = *static_cast<syle_vm_irq_sink *>(raw);
                        s.request_poweroff(s.ctx);
                    };
                auto &device = _owned_devices.construct();
                vm_devices::device_bindings bindings{
                    devs.pit2,         devs.uart,          devs.pic,          devs.legacy,
                    devs.hpet,         devs.hpet_deliv,    devs.hpet_guard,   devs.post,
                    devs.rtc,          devs.rtc_guard,     devs.fwcfg,        devs.ps2,
                    devs.pci,          devs.console,       devs.ioapic,       devs.disk_readonly,
                    devs.disk_writable, devs.disk_access,  devs.block_work,   {}};
                if (owned) {
                    auto &bank = device.state();
                    bindings = {&bank.pit2,
                                nullptr,
                                &bank.pic,
                                &bank.legacy,
                                &bank.hpet,
                                &bank.hpet_delivery,
                                &bank.hpet_access,
                                &bank.post,
                                &bank.rtc,
                                &bank.rtc_access,
                                &bank.firmware_config,
                                &bank.ps2,
                                &bank.pci,
                                &bank.console,
                                &bank.ioapic,
                                &bank.disk_readonly,
                                &bank.disk_writable,
                                &bank.disk_access,
                                &bank.block_work,
                                {}};
                }
                if (!device.bind(bindings, callbacks)) {
                    _owned_devices.reset();
                    _irq_sink = {};
                    return false;
                }
                _devices = &device;
                // The gate's release publication covers the complete bank, bindings and pointer.
                if (!_runtime.open()) {
                    _devices = nullptr;
                    _owned_devices.reset();
                    _irq_sink = {};
                    return false;
                }
                device.attach_bus(_bus, _bus_binding, &_clock);
                return true;
            }

            vm_run_result drive(const vm_run_ops &, uint64_t budget,
                                const detail::runtime_gate *admission = nullptr, bool single_round = false) noexcept;
            void stop_cpus() noexcept;
            void initialize(uint64_t manager, const guest_backend *, void *) noexcept;
            [[nodiscard]] int64_t dispose() noexcept;
            [[nodiscard]] int64_t call_locked(uint64_t operation, uint64_t handle, uint64_t argument) noexcept;

            detail::runtime_gate _runtime{};
            bool _burst_busy{};
            bool _repeat_busy{};
            bool _entry_busy{};
            guest_control _state{};
            quarantine_stage _quarantine{quarantine_stage::none};
            detail::object_slot<vcpu> _cpus[SYLE_GUEST_MAX_VCPUS];
            region_slot _regions[512]{};
            detail::object_slot<vmem> _memory;
            virq _irq{};
            vclock _clock{};
            c_clock_adapter _clock_adapter{};
            syle_vm_irq_sink _irq_sink{};
            detail::object_slot<vm_devices::vdev> _owned_devices;
            vm_devices::vdev *_devices{};
            vm_scheduler _scheduler{};
            exit_dispatcher _dispatcher{};
            bus _bus{};
            vm_detail::bus_binding _bus_binding{};
            detail::atomic_tx_state _step_tx{};
            bool _backend_active{};
            vm_run_ops _run_ops{};
            uint64_t _run_budget{};
    };

}  // namespace syle
#endif
