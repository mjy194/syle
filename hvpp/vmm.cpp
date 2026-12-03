#include "vmm.hpp"
#include "support/busy_scope.hpp"
#include <cstddef>
#include <new>

namespace syle {

vmm::vmm(uint64_t bootstrap_manager) noexcept {
    _vm._state.manager = bootstrap_manager;
}

vmm::~vmm() noexcept {
    if (_phase != HV_INSTANCE_EMPTY || _transitioning) __builtin_trap();
}

vmm::view vmm::state() noexcept {
    return {_vm._state, _hv.state(), _phase, _transitioning, &_vm};
}

vmm::view vmm::legacy_state(hv_instance& instance) noexcept {
    return {instance.vm, hv::legacy_state(instance), instance.phase, instance.transitioning, nullptr};
}

bool vmm::initialize(view state, uint64_t owner, const guest_backend* backend,
    void* context, const hv_instance_resources* resources, void* resource_context) noexcept {
    if (state._phase != HV_INSTANCE_EMPTY || state._transitioning ||
        state._hypervisor._resources_owned || state._hypervisor._service_registered ||
        !owner || !backend || !backend->prepare || !backend->start || !backend->stop ||
        !backend->release || (resources && (!resources->acquire || !resources->release)))
        return false;
    uint64_t generation = state._machine.generation;
    vm::initialize_legacy(state._machine, owner, backend, context);
    state._machine.generation = generation;
    state._hypervisor._resources = resources ? *resources : hv_instance_resources{};
    state._hypervisor._resource_context = resource_context;
    state._phase = HV_INSTANCE_DISABLED;
    return true;
}

bool vmm::initialize(uint64_t owner, const guest_backend* backend, void* context,
    const hv_instance_resources* resources, void* resource_context) noexcept {
    return !_manager_closed && initialize(state(), owner, backend, context,
                                         resources, resource_context);
}

int64_t vmm::enable(view state) noexcept {
    if (state._transitioning || state._machine.busy) return -SYLE_GUEST_EBUSY;
    if (state._phase == HV_INSTANCE_DRAINING) return -SYLE_GUEST_EQUARANTINED;
    if (state._phase == HV_INSTANCE_EMPTY) return -SYLE_GUEST_ENOTSUP;
    if (state._phase == HV_INSTANCE_ENABLED) return 0;
    if (state._hypervisor._resources.acquire) {
        int64_t result;
        {
            detail::busy_scope busy(state._transitioning);
            result = hv::acquire(state._hypervisor);
        }
        if (result) {
            state._phase = HV_INSTANCE_DRAINING;
            return result;
        }
    }
    state._phase = HV_INSTANCE_ENABLED;
    return 0;
}

int64_t vmm::disable(view state) noexcept {
    if (state._transitioning || state._machine.busy) return -SYLE_GUEST_EBUSY;
    if (state._phase == HV_INSTANCE_EMPTY ||
        (state._phase == HV_INSTANCE_DISABLED && !state._hypervisor._service_registered)) return 0;
    detail::busy_scope busy(state._transitioning);
    state._phase = HV_INSTANCE_DRAINING;
    int64_t result = vm::call_legacy(state._machine, state._machine.manager,
                                    SYLE_GUEST_REAP, 0, 0);
    if (!result && state._logical) {
        for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i)
            if (state._logical->cpu(i)) return -SYLE_GUEST_EQUARANTINED;
    }
    if (!result) result = hv::release(state._hypervisor);
    if (!result) state._phase = HV_INSTANCE_DISABLED;
    return result;
}

int64_t vmm::release(view state) noexcept {
    int64_t result = disable(state);
    if (result) return result;
    uint64_t generation = state._machine.generation;
    state._machine = {};
    state._machine.generation = generation;
    hv::reset(state._hypervisor);
    state._phase = HV_INSTANCE_EMPTY;
    return 0;
}

int64_t vmm::call(view state, uint64_t owner, uint64_t operation,
                  uint64_t handle, uint64_t argument) noexcept {
    if (!owner || owner != state._machine.manager) return -SYLE_GUEST_EPERM;
    if (state._transitioning) return -SYLE_GUEST_EBUSY;
    if (state._phase == HV_INSTANCE_DRAINING) return -SYLE_GUEST_EQUARANTINED;
    if (state._phase != HV_INSTANCE_ENABLED) return -SYLE_GUEST_ENOTSUP;
    return state._logical ? state._logical->call(owner, operation, handle, argument) :
        vm::call_legacy(state._machine, owner, operation, handle, argument);
}

int64_t vmm::enable() noexcept { return enable(state()); }
int64_t vmm::disable() noexcept { return disable(state()); }
int64_t vmm::shutdown() noexcept {
    const auto result = release(state());
    if (!result) {
        _vm._memory = nullptr;
        _memory.reset();
    }
    return result;
}
int64_t vmm::call(uint64_t owner, uint64_t operation,
                  uint64_t handle, uint64_t argument) noexcept {
    return call(state(), owner, operation, handle, argument);
}

int64_t vmm::exit_manager() noexcept {
    if (_manager_closed) return -SYLE_GUEST_EPERM;
    int64_t result = shutdown();
    if (!result) _manager_closed = true;
    return result;
}

bool vmm::powered_off() const noexcept {
    return _phase == HV_INSTANCE_ENABLED && _vm._state.state == SYLE_GUEST_POWERED_OFF;
}

bool vmm::register_service(const hv_instance_service* service, void* context,
                           const void** hv_identity) noexcept {
    if (!hv_identity || _manager_closed || _transitioning ||
        (_phase != HV_INSTANCE_ENABLED && _phase != HV_INSTANCE_DISABLED)) return false;
    if (!hv::register_service(_hv.state(), service, context)) return false;
    *hv_identity = &_hv;
    return true;
}

bool vmm::initialize_legacy(hv_instance& instance, uint64_t owner,
    const guest_backend* backend, void* context, const hv_instance_resources* resources,
    void* resource_context) noexcept {
    return initialize(legacy_state(instance), owner, backend, context, resources, resource_context);
}
int64_t vmm::enable_legacy(hv_instance& instance) noexcept { return enable(legacy_state(instance)); }
int64_t vmm::disable_legacy(hv_instance& instance) noexcept { return disable(legacy_state(instance)); }
int64_t vmm::release_legacy(hv_instance& instance) noexcept { return release(legacy_state(instance)); }
int64_t vmm::call_legacy(hv_instance& instance, uint64_t owner, uint64_t operation,
                        uint64_t handle, uint64_t argument) noexcept {
    return call(legacy_state(instance), owner, operation, handle, argument);
}

namespace {
/* Only raw bytes have static lifetime. No global vmm constructor, destructor
 * registration, allocation or local-static guard is emitted. Management is
 * serialized on the BSP, before or during the established control ABI. */
alignas(vmm) constinit std::byte management_storage[sizeof(vmm)]{};
constinit vmm* management_instance{};
} // namespace
vmm& management() noexcept {
    if (!management_instance) management_instance = ::new (management_storage) vmm(1);
    return *management_instance;
}
} // namespace syle

extern "C" bool syle_vmm_initialize(hv_instance* instance, uint64_t owner,
    const guest_backend* backend, void* context, const hv_instance_resources* resources,
    void* resource_context) {
    return instance && syle::vmm::initialize_legacy(*instance, owner, backend, context,
                                                  resources, resource_context);
}
extern "C" int64_t syle_vmm_enable(hv_instance* instance) {
    return instance ? syle::vmm::enable_legacy(*instance) : -SYLE_GUEST_EINVAL;
}
extern "C" int64_t syle_vmm_disable(hv_instance* instance) {
    return instance ? syle::vmm::disable_legacy(*instance) : -SYLE_GUEST_EINVAL;
}
extern "C" int64_t syle_vmm_release(hv_instance* instance) {
    return instance ? syle::vmm::release_legacy(*instance) : -SYLE_GUEST_EINVAL;
}
extern "C" int64_t syle_vmm_call(hv_instance* instance, uint64_t owner,
    uint64_t operation, uint64_t handle, uint64_t argument) {
    return instance ? syle::vmm::call_legacy(*instance, owner, operation, handle, argument) :
        -SYLE_GUEST_EPERM;
}

extern "C" bool hv_management_register(const guest_backend* backend, void* context,
    const hv_instance_resources* resources, void* resource_context) {
    return syle::management().initialize(1, backend, context, resources, resource_context);
}
extern "C" bool hv_management_bind(const guest_backend* backend, void* context) {
    return hv_management_register(backend, context, nullptr, nullptr) && hv_enable() == 0;
}
extern "C" bool hv_management_register_service(const hv_instance_service* service,
    void* context, const void** hv_identity) {
    return syle::management().register_service(service, context, hv_identity);
}
extern "C" int64_t hv_enable(void) { return syle::management().enable(); }
extern "C" int64_t hv_disable(void) { return syle::management().disable(); }
extern "C" int64_t hv_management_call(uint64_t operation, uint64_t handle, uint64_t argument) {
    return syle::management().call(1, operation, handle, argument);
}
extern "C" int64_t hv_management_exit(void) { return syle::management().exit_manager(); }
extern "C" bool hv_management_powered_off(void) { return syle::management().powered_off(); }
