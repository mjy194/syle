#ifndef SYLE_CORE_VMM_HPP
#define SYLE_CORE_VMM_HPP

#include "hv/hv.hpp"
#include "vm/vm.hpp"
#include "support/object_slot.hpp"
#include "memory_binding.hpp"

namespace syle {

/* Stable single-VM management root. shutdown must succeed before destruction;
 * a failed close cannot be hidden by a destructor or forgotten C++ handle. */
class vmm final {
public:
    explicit vmm(uint64_t bootstrap_manager = 1) noexcept;
    ~vmm() noexcept;
    vmm(const vmm&) = delete;
    vmm& operator=(const vmm&) = delete;
    vmm(vmm&&) = delete;
    vmm& operator=(vmm&&) = delete;

    [[nodiscard]] bool initialize(uint64_t owner, const guest_backend*, void*,
        const hv_instance_resources*, void* resource_context) noexcept;
    [[nodiscard]] int64_t enable() noexcept;
    [[nodiscard]] int64_t disable() noexcept;
    [[nodiscard]] int64_t shutdown() noexcept;
    [[nodiscard]] int64_t call(uint64_t owner, uint64_t operation,
                               uint64_t handle, uint64_t argument) noexcept;
    [[nodiscard]] int64_t exit_manager() noexcept;
    [[nodiscard]] bool powered_off() const noexcept;
    [[nodiscard]] bool register_service(const hv_instance_service*, void*,
                                         const void** hv_identity) noexcept;

    [[nodiscard]] bool bind_cpu(unsigned, lvs_state*) noexcept;
    [[nodiscard]] bool close_cpu(unsigned, lvs_state*) noexcept;
    [[nodiscard]] bool bind_memory(firmware_memory*, const fwm_cpp_lifecycle_ops*) noexcept;
    [[nodiscard]] memory_binding* find_memory(const firmware_memory*) noexcept;
    [[nodiscard]] vm& machine() noexcept { return _vm; }

    /* C compatibility records borrow the exact policy through reference views.
     * They neither instantiate another owner nor duplicate lifecycle policy. */
    [[nodiscard]] static bool initialize_legacy(hv_instance&, uint64_t owner,
        const guest_backend*, void*, const hv_instance_resources*, void*) noexcept;
    [[nodiscard]] static int64_t enable_legacy(hv_instance&) noexcept;
    [[nodiscard]] static int64_t disable_legacy(hv_instance&) noexcept;
    [[nodiscard]] static int64_t release_legacy(hv_instance&) noexcept;
    [[nodiscard]] static int64_t call_legacy(hv_instance&, uint64_t owner,
        uint64_t operation, uint64_t handle, uint64_t argument) noexcept;

private:
    struct view {
        guest_control& _machine;
        hv::view _hypervisor;
        hv_instance_phase& _phase;
        bool& _transitioning;
        vm* _logical;
    };
    [[nodiscard]] view state() noexcept;
    [[nodiscard]] static view legacy_state(hv_instance&) noexcept;
    [[nodiscard]] static bool initialize(view, uint64_t owner,
        const guest_backend*, void*, const hv_instance_resources*, void*) noexcept;
    [[nodiscard]] static int64_t enable(view) noexcept;
    [[nodiscard]] static int64_t disable(view) noexcept;
    [[nodiscard]] static int64_t release(view) noexcept;
    [[nodiscard]] static int64_t call(view, uint64_t owner, uint64_t operation,
                                     uint64_t handle, uint64_t argument) noexcept;

    hv _hv{};
    vm _vm{};
    hv_instance_phase _phase{HV_INSTANCE_EMPTY};
    bool _transitioning{};
    bool _manager_closed{};
    detail::object_slot<memory_binding> _memory;
};

/* Internal C ABI composition root; runtime components do not call this. */
vmm& management() noexcept;

} // namespace syle
#endif
