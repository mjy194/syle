#ifndef SYLE_CORE_VM_HPP
#define SYLE_CORE_VM_HPP

#include "guest_control.h"
#include "bus.hpp"
#include "../support/object_slot.hpp"
#include "../support/runtime_gate.hpp"
#include "scheduler.hpp"
#include "vclock.hpp"
#include "irq/virq.hpp"
#include "vcpu/vcpu.hpp"
#include "vmem/vmem.hpp"

namespace syle {

    class vmm;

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

            [[nodiscard]] vcpu *create_cpu(unsigned id, hvcpu &hw) noexcept;
            [[nodiscard]] bool destroy_cpu(unsigned id) noexcept;
            void tick_timers(uint64_t now_ns) noexcept;
            [[nodiscard]] exit_act step_cpu(unsigned id, uint32_t pcpu_id, hv_exit &out_exit) noexcept;

            [[nodiscard]] bool bind_memory(hv::mmu mmu, const void *machine) noexcept {
                if (_memory.get() || !mmu.bound() || !machine || !_runtime.closed_and_drained())
                    return false;
                _memory.construct(mmu, _regions, 512, machine);
                return true;
            }

            [[nodiscard]] bool unbind_memory() noexcept;
            [[nodiscard]] vmem *memory() noexcept { return _memory.get(); }
            [[nodiscard]] const vmem *memory() const noexcept { return _memory.get(); }
            [[nodiscard]] virq &irq() noexcept { return _irq; }
            [[nodiscard]] const virq &irq() const noexcept { return _irq; }
            [[nodiscard]] vclock &clock() noexcept { return _clock; }
            [[nodiscard]] vm_scheduler &scheduler() noexcept { return _scheduler; }
            [[nodiscard]] bus &dev_bus() noexcept { return _bus; }
            [[nodiscard]] bus &devs() noexcept { return _bus; }

            [[nodiscard]] bool bind_c_clock(void *ctx, bool (*sample_ns)(void *, uint64_t *)) noexcept;
            [[nodiscard]] bool unbind_devices() noexcept;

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
            static bool dispatch_ipi_thunk(void *raw, uint32_t dest_id, uint8_t mode, uint8_t vec) noexcept;
            bool dispatch_ipi(uint32_t dest_id, uint8_t mode, uint8_t vec) noexcept;
            bool teardown_owned_devices() noexcept;
            [[nodiscard]] int64_t stop_locked(bool for_drain = false) noexcept;
            [[nodiscard]] int64_t stop_for_drain() noexcept;
            [[nodiscard]] int64_t quiesce_locked() noexcept;

            void stop_cpus() noexcept;
            void initialize(uint64_t manager, const guest_backend *, void *) noexcept;
            [[nodiscard]] int64_t dispose() noexcept;
            [[nodiscard]] int64_t call_locked(uint64_t operation, uint64_t handle, uint64_t argument) noexcept;

            detail::runtime_gate _runtime{};
            guest_control _state{};
            quarantine_stage _quarantine{quarantine_stage::none};
            detail::object_slot<vcpu> _cpus[SYLE_GUEST_MAX_VCPUS];
            region_slot _regions[512]{};
            detail::object_slot<vmem> _memory;
            virq _irq{};
            vclock _clock{};
            c_clock_adapter _clock_adapter{};
            vm_scheduler _scheduler{};
            bus _bus{};
            bool _backend_active{};
    };

}  // namespace syle
#endif
