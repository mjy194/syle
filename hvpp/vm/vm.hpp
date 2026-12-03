#ifndef SYLE_CORE_VM_HPP
#define SYLE_CORE_VM_HPP

#include "../../hv/guest_control.h"
#include "../support/object_slot.hpp"
#include "run.h"
#include "scheduler.hpp"
#include "vclock.hpp"
#include "vcpu/vcpu.hpp"

namespace syle {

    class vmm;
    class vmem;

    namespace vm_devices {
        class vdev;
    }

    /* The one VM admitted by this management backend. The C execution backend
     * still owns its native firmware data; this object owns lifecycle policy and
     * its stable handle generation. No second control state machine is retained. */
    enum class step_reason : uint8_t { yielded = 0, idle, powered_off, reset_requested, faulted };
    enum class slice_outcome : uint8_t { continue_run = 0, pause_spin, powered_off, reset_requested, faulted };

    struct step_result {
            step_reason reason{step_reason::yielded};
            uint64_t slices_executed{};
    };

    using slice_fn = slice_outcome (*)(void *ctx, uint32_t cpu_id) noexcept;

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

            void bind_devices(vm_devices::vdev *devs) noexcept {
                _devices = devs;
            }

            [[nodiscard]] vm_scheduler &scheduler() noexcept {
                return _scheduler;
            }

            [[nodiscard]] bool bind_execution(const vm_run_ops &, uint64_t budget) noexcept;

            [[nodiscard]] vm_run_result run() noexcept {
                return drive(_run_ops, _run_budget);
            }

            [[nodiscard]] step_result step(uint64_t budget_slices, uint32_t cpu_count,
                                           vm_scheduler::runnable_fn is_runnable, slice_fn run_slice,
                                           void *ctx) noexcept;

        private:
            friend class vmm;
            vm_run_result drive(const vm_run_ops &, uint64_t budget) noexcept;
            void initialize(uint64_t manager, const guest_backend *, void *) noexcept;
            [[nodiscard]] int64_t dispose() noexcept;
            [[nodiscard]] int64_t call_locked(uint64_t operation, uint64_t handle, uint64_t argument) noexcept;

            guest_control _state{};
            detail::object_slot<vcpu> _cpus[SYLE_GUEST_MAX_VCPUS];
            vmem *_memory{};  // Bound by VMM; no management/HV back reference.
            vclock _clock{};
            vm_devices::vdev *_devices{};
            vm_scheduler _scheduler{};
            bool _step_busy{}, _step_failed{}, _backend_active{};
            vm_run_ops _run_ops{};
            uint64_t _run_budget{};
    };

}  // namespace syle
#endif
