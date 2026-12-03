#ifndef SYLE_CORE_VMM_HPP
#define SYLE_CORE_VMM_HPP

#include "hv/hv.hpp"
#include "memory_binding.hpp"
#include "support/object_slot.hpp"
#include "vm/vm.hpp"

namespace syle {

    /* Stable single-VM management root. shutdown must succeed before destruction;
     * a failed close cannot be hidden by a destructor or forgotten C++ handle. */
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
            [[nodiscard]] memory_binding *find_memory(const firmware_memory *) noexcept;

            [[nodiscard]] host_lane_pool &lanes() noexcept {
                return _hv.lanes();
            }

            [[nodiscard]] bool bind_execution(const vm_run_ops &ops, uint64_t budget) noexcept {
                return !_manager_closed && (_phase == HV_INSTANCE_DISABLED || _phase == HV_INSTANCE_ENABLED) &&
                       ops.context == _vm._state.context && _vm.bind_execution(ops, budget);
            }

            [[nodiscard]] bool run(void *context, vm_run_result &result) noexcept {
                if (_phase != HV_INSTANCE_ENABLED || _manager_closed || _transitioning ||
                    context != _vm._state.context || _vm._state.state == SYLE_GUEST_EMPTY ||
                    _vm._state.state == SYLE_GUEST_QUARANTINED)
                    return false;
                result = _vm.run();
                return result.outcome != VM_ROUND_FAILED;
            }

            [[nodiscard]] vm &machine() noexcept {
                return _vm;
            }

        private:
            hv _hv{};
            vm _vm{};
            hv_instance_phase _phase{HV_INSTANCE_EMPTY};
            bool _transitioning{};
            bool _manager_closed{};
            detail::object_slot<memory_binding> _memory;
    };

}  // namespace syle
#endif
