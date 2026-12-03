#ifndef SYLE_CORE_VM_HPP
#define SYLE_CORE_VM_HPP

#include "../../hv/guest_control.h"
#include "../support/object_slot.hpp"
#include "exit_dispatch.hpp"
#include "run.h"
#include "runtime_abi.h"
#include "scheduler.hpp"
#include "vclock.hpp"
#include "vcpu/vcpu.hpp"

namespace syle {

    class vmm;
    class vmem;

    namespace vm_devices {
        class vdev;
    }

    /* The one VM admitted by this management backend. Owns lifecycle policy,
     * stable handle generation, virtual clock, scheduler, and resident vdev storage. */
    using slice_fn = slice_outcome (*)(void *ctx, uint32_t cpu_id) noexcept;
    using fetch_exit_fn = bool (*)(void *ctx, uint32_t cpu_id, vm_exit_info &out) noexcept;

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

            [[nodiscard]] vcpu *cpu(unsigned id) noexcept {
                return id < SYLE_GUEST_MAX_VCPUS ? _cpus[id].get() : nullptr;
            }

            [[nodiscard]] vmem *memory() noexcept {
                return _memory;
            }

            [[nodiscard]] vclock &clock() noexcept {
                return _clock;
            }

            [[nodiscard]] vm_devices::vdev *devices() noexcept {
                return _devices;
            }

            /* Bind an externally owned vdev (e.g. unit tests) when no owned vdev is active. */
            void bind_devices(vm_devices::vdev *devs) noexcept {
                if (_owned_devices)
                    teardown_owned_devices();
                _devices = devs;
            }

            /* Bind and start the VM's monotonic clock from a C host sampler (per-VM, zero globals). */
            [[nodiscard]] bool bind_c_clock(void *ctx, bool (*sample_ns)(void *, uint64_t *)) noexcept;

            /* Emplace and own a resident vdev inside VM storage; auto-quiesced & destroyed in dispose(). */
            [[nodiscard]] bool emplace_devices(const syle_vm_device_bindings &devs, const syle_vm_irq_sink *sink,
                                               vm_devices::vdev *(*factory)(void *storage, size_t cap,
                                                                            const syle_vm_device_bindings &,
                                                                            const syle_vm_irq_sink *) noexcept,
                                               void (*teardown)(vm_devices::vdev *) noexcept) noexcept;
            void unbind_devices() noexcept;

            [[nodiscard]] vm_scheduler &scheduler() noexcept {
                return _scheduler;
            }

            [[nodiscard]] bool bind_execution(const vm_run_ops &, uint64_t budget) noexcept;

            [[nodiscard]] vm_run_result run() noexcept {
                return drive(_run_ops, _run_budget);
            }

            [[nodiscard]] exit_dispatcher &dispatcher() noexcept {
                return _dispatcher;
            }

            [[nodiscard]] bool bind_exit_handlers(const vm_exit_handlers &handlers) noexcept {
                return _dispatcher.bind(handlers);
            }

            [[nodiscard]] vm_exit_action dispatch_exit(const vm_exit_info &info) noexcept {
                return _dispatcher.dispatch(info);
            }

            [[nodiscard]] vm_run_result step(uint64_t budget_slices, uint32_t cpu_count,
                                             vm_scheduler::runnable_fn is_runnable, slice_fn run_slice,
                                             void *ctx) noexcept;

            /* Forward execution chain: scheduler -> vCPU exit fetch -> VM exit_dispatcher (no singleton). */
            [[nodiscard]] vm_run_result step_exits(uint64_t budget_slices, uint32_t cpu_count,
                                                   vm_scheduler::runnable_fn is_runnable, fetch_exit_fn fetch_exit,
                                                   void *ctx) noexcept;

        private:
            friend class vmm;

            struct c_clock_adapter {
                    void *ctx{};
                    bool (*sample_ns)(void *, uint64_t *){};
            };

            static bool sample_c_clock(void *raw, uint64_t &out_ns, uint64_t &out_epoch) noexcept;
            void teardown_owned_devices() noexcept;

            vm_run_result drive(const vm_run_ops &, uint64_t budget) noexcept;
            void initialize(uint64_t manager, const guest_backend *, void *) noexcept;
            [[nodiscard]] int64_t dispose() noexcept;
            [[nodiscard]] int64_t call_locked(uint64_t operation, uint64_t handle, uint64_t argument) noexcept;

            guest_control _state{};
            detail::object_slot<vcpu> _cpus[SYLE_GUEST_MAX_VCPUS];
            vmem *_memory{};  // Bound by VMM; no management/HV back reference.
            vclock _clock{};
            c_clock_adapter _clock_adapter{};
            syle_vm_irq_sink _irq_sink{};
            alignas(16) unsigned char _device_storage[256]{};
            vm_devices::vdev *_owned_devices{};
            void (*_teardown_devices)(vm_devices::vdev *) noexcept {};
            vm_devices::vdev *_devices{};
            vm_scheduler _scheduler{};
            exit_dispatcher _dispatcher{};
            detail::atomic_tx_state _step_tx{};
            bool _backend_active{};
            vm_run_ops _run_ops{};
            uint64_t _run_budget{};
    };

}  // namespace syle
#endif
