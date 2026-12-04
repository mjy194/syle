#include "legacy_bridge.hpp"

#include <limits.h>

#include <cstddef>
#include <new>

#include "../../hv/core/instance.h"
#include "../support/busy_scope.hpp"

namespace syle {

    namespace {

        void vm_init_raw(guest_control &state, uint64_t manager, const guest_backend *backend, void *context) noexcept {
            state = {};
            state.manager = manager;
            state.context = context;
            if (backend && backend->prepare && backend->start && backend->stop && backend->release && manager) {
                state.backend = *backend;
                state.configured = true;
            }
        }

        int64_t vm_dispose_raw(guest_control &state) noexcept {
            if (state.state == SYLE_GUEST_RUNNING || state.state == SYLE_GUEST_QUARANTINED) {
                if (state.backend.stop(state.context)) {
                    state.state = SYLE_GUEST_QUARANTINED;
                    return -SYLE_GUEST_EQUARANTINED;
                }
                state.state = SYLE_GUEST_STOPPED;
            }
            if (state.backend.release(state.context)) {
                state.state = SYLE_GUEST_QUARANTINED;
                return -SYLE_GUEST_EQUARANTINED;
            }
            state.state = SYLE_GUEST_EMPTY;
            state.handle = 0;
            return 0;
        }

        int64_t vm_call_locked_raw(guest_control &state, uint64_t operation, uint64_t handle,
                                   uint64_t argument) noexcept {
            if (operation < SYLE_GUEST_CREATE || operation > SYLE_GUEST_CONSOLE_SPACE)
                return -SYLE_GUEST_EINVAL;
            if (operation == SYLE_GUEST_CREATE) {
                uint64_t profile = argument;
#ifdef SYLE_M2_RUNTIME_SMP
                    if ((argument >> SYLE_GUEST_CREATE_VCPU_SHIFT) > SYLE_GUEST_MAX_VCPUS)
                        return -SYLE_GUEST_EINVAL;
                    profile = argument & SYLE_GUEST_CREATE_PROFILE_MASK;
#endif

                bool valid_profile = profile == SYLE_GUEST_BOOT_PROFILE;
#ifdef SYLE_M2_NESTED
                    valid_profile |= profile == SYLE_GUEST_NESTED_BOOT_PROFILE;
#endif

                if (handle || !valid_profile)
                    return -SYLE_GUEST_EINVAL;
                if (!state.configured)
                    return -SYLE_GUEST_ENOTSUP;
                if (state.state != SYLE_GUEST_EMPTY)
                    return -SYLE_GUEST_EBUSY;
                if (state.generation == INT64_MAX)
                    return -SYLE_GUEST_EEXHAUSTED;
                state.handle = ++state.generation;
                state.state = SYLE_GUEST_READY;
                if (state.backend.prepare(state.context, argument)) {
                    state.state = SYLE_GUEST_QUARANTINED;
                    if (vm_dispose_raw(state))
                        return -SYLE_GUEST_EQUARANTINED;
                    return -SYLE_GUEST_EBACKEND;
                }
                return static_cast<int64_t>(state.handle);
            }
            if (operation == SYLE_GUEST_CONSOLE_SEND ? argument > 255 : argument != 0)
                return -SYLE_GUEST_EINVAL;
            if (!state.configured)
                return -SYLE_GUEST_ENOTSUP;
            if (operation == SYLE_GUEST_REAP) {
                if (handle)
                    return -SYLE_GUEST_EINVAL;
                return state.state == SYLE_GUEST_EMPTY ? 0 : vm_dispose_raw(state);
            }
            if (!handle || handle != state.handle || state.state == SYLE_GUEST_EMPTY)
                return -SYLE_GUEST_ENOENT;
            if (operation == SYLE_GUEST_STATUS)
                return state.state;
            if (operation == SYLE_GUEST_DESTROY)
                return vm_dispose_raw(state);
            if (state.state == SYLE_GUEST_QUARANTINED)
                return -SYLE_GUEST_EQUARANTINED;
            if (operation == SYLE_GUEST_CONSOLE_SPACE) {
                if (state.state != SYLE_GUEST_RUNNING)
                    return -SYLE_GUEST_ESTATE;
                if (!state.backend.console_space)
                    return -SYLE_GUEST_ENOTSUP;
                int available = state.backend.console_space(state.context);
                return available > 16 ? -SYLE_GUEST_EBACKEND : available;
            }
            if (operation == SYLE_GUEST_CONSOLE_SEND)
                return state.backend.console_send
                           ? state.backend.console_send(state.context, static_cast<uint8_t>(argument))
                           : -SYLE_GUEST_ENOTSUP;
            if (operation == SYLE_GUEST_CONSOLE_RECV)
                return state.backend.console_recv ? state.backend.console_recv(state.context) : -SYLE_GUEST_ENOTSUP;
            if (operation == SYLE_GUEST_START || operation == SYLE_GUEST_STEP) {
                if (operation == SYLE_GUEST_STEP
                        ? state.state != SYLE_GUEST_RUNNING
                        : (state.state != SYLE_GUEST_READY && state.state != SYLE_GUEST_STOPPED &&
                           state.state != SYLE_GUEST_POWERED_OFF))
                    return -SYLE_GUEST_ESTATE;
                int result = state.backend.start(state.context);
                if (result == SYLE_GUEST_POWERED_OFF) {
                    state.state = SYLE_GUEST_POWERED_OFF;
                    return result;
                }
                if (result) {
                    state.state = SYLE_GUEST_QUARANTINED;
                    return -SYLE_GUEST_EBACKEND;
                }
                state.state = SYLE_GUEST_RUNNING;
                return 0;
            }
            if (state.state == SYLE_GUEST_STOPPED)
                return 0;
            if (state.state != SYLE_GUEST_RUNNING)
                return -SYLE_GUEST_ESTATE;
            if (state.backend.stop(state.context)) {
                state.state = SYLE_GUEST_QUARANTINED;
                return -SYLE_GUEST_EQUARANTINED;
            }
            state.state = SYLE_GUEST_STOPPED;
            return 0;
        }

        int64_t vm_call_raw(guest_control &state, uint64_t caller, uint64_t operation, uint64_t handle,
                            uint64_t argument) noexcept {
            if (!caller || caller != state.manager)
                return -SYLE_GUEST_EPERM;
            if (state.busy)
                return -SYLE_GUEST_EBUSY;
            detail::busy_scope busy(state.busy);
            return vm_call_locked_raw(state, operation, handle, argument);
        }

        int64_t vm_owner_exit_raw(guest_control &state, uint64_t caller) noexcept {
            if (!caller || caller != state.manager)
                return -SYLE_GUEST_EPERM;
            if (state.busy)
                return -SYLE_GUEST_EBUSY;
            int64_t result;
            {
                detail::busy_scope busy(state.busy);
                result = state.state == SYLE_GUEST_EMPTY ? 0 : vm_dispose_raw(state);
            }
            if (!result)
                state.manager = 0;
            return result;
        }

        int64_t hv_acquire_raw(hv_instance &inst) noexcept {
            if (!inst.resources.acquire)
                return 0;
            inst.resources_owned = true;
            return inst.resources.acquire(inst.resource_context) ? -SYLE_GUEST_EQUARANTINED : 0;
        }

        int64_t hv_release_raw(hv_instance &inst) noexcept {
            if (inst.service_registered && inst.service.drain(inst.service_context))
                return -SYLE_GUEST_EQUARANTINED;
            if (inst.resources_owned) {
                if (inst.resources.release(inst.resource_context))
                    return -SYLE_GUEST_EQUARANTINED;
                inst.resources_owned = false;
            }
            return 0;
        }

        int64_t vmm_disable_raw(hv_instance &inst) noexcept {
            if (inst.transitioning || inst.vm.busy)
                return -SYLE_GUEST_EBUSY;
            if (inst.phase == HV_INSTANCE_EMPTY || (inst.phase == HV_INSTANCE_DISABLED && !inst.service_registered))
                return 0;
            detail::busy_scope busy(inst.transitioning);
            inst.phase = HV_INSTANCE_DRAINING;
            int64_t result = vm_call_raw(inst.vm, inst.vm.manager, SYLE_GUEST_REAP, 0, 0);
            if (!result)
                result = hv_release_raw(inst);
            if (!result)
                inst.phase = HV_INSTANCE_DISABLED;
            return result;
        }

        alignas(vmm) constinit std::byte management_storage[sizeof(vmm)]{};
        constinit vmm *management_instance{};

    }  // namespace

    vmm &management() noexcept {
        if (!management_instance)
            management_instance = ::new (management_storage) vmm(1);
        return *management_instance;
    }

}  // namespace syle

extern "C" void syle_vm_initialize(guest_control *state, uint64_t manager, const guest_backend *backend,
                                   void *context) {
    if (state)
        syle::vm_init_raw(*state, manager, backend, context);
}

extern "C" int64_t syle_vm_call(guest_control *state, uint64_t caller, uint64_t operation, uint64_t handle,
                                uint64_t argument) {
    return state ? syle::vm_call_raw(*state, caller, operation, handle, argument) : -SYLE_GUEST_EINVAL;
}

extern "C" int64_t syle_vm_owner_exit(guest_control *state, uint64_t caller) {
    return state ? syle::vm_owner_exit_raw(*state, caller) : -SYLE_GUEST_EINVAL;
}

extern "C" bool syle_vmm_initialize(hv_instance *instance, uint64_t owner, const guest_backend *backend, void *context,
                                    const hv_instance_resources *resources, void *resource_context) {
    if (!instance || instance->phase != HV_INSTANCE_EMPTY || instance->transitioning || instance->resources_owned ||
        instance->service_registered || !owner || !backend || !backend->prepare || !backend->start || !backend->stop ||
        !backend->release || (resources && (!resources->acquire || !resources->release)))
        return false;
    uint64_t generation = instance->vm.generation;
    syle::vm_init_raw(instance->vm, owner, backend, context);
    instance->vm.generation = generation;
    instance->resources = resources ? *resources : hv_instance_resources{};
    instance->resource_context = resource_context;
    instance->phase = HV_INSTANCE_DISABLED;
    return true;
}

extern "C" int64_t syle_vmm_enable(hv_instance *instance) {
    if (!instance)
        return -SYLE_GUEST_EINVAL;
    if (instance->transitioning || instance->vm.busy)
        return -SYLE_GUEST_EBUSY;
    if (instance->phase == HV_INSTANCE_DRAINING)
        return -SYLE_GUEST_EQUARANTINED;
    if (instance->phase == HV_INSTANCE_EMPTY)
        return -SYLE_GUEST_ENOTSUP;
    if (instance->phase == HV_INSTANCE_ENABLED)
        return 0;
    if (instance->resources.acquire) {
        int64_t result;
        {
            syle::detail::busy_scope busy(instance->transitioning);
            result = syle::hv_acquire_raw(*instance);
        }
        if (result) {
            instance->phase = HV_INSTANCE_DRAINING;
            return result;
        }
    }
    instance->phase = HV_INSTANCE_ENABLED;
    return 0;
}

extern "C" int64_t syle_vmm_disable(hv_instance *instance) {
    return instance ? syle::vmm_disable_raw(*instance) : -SYLE_GUEST_EINVAL;
}

extern "C" int64_t syle_vmm_release(hv_instance *instance) {
    if (!instance)
        return -SYLE_GUEST_EINVAL;
    int64_t result = syle::vmm_disable_raw(*instance);
    if (result)
        return result;
    uint64_t generation = instance->vm.generation;
    instance->vm = {};
    instance->vm.generation = generation;
    instance->resources = {};
    instance->resource_context = nullptr;
    instance->service = {};
    instance->service_context = nullptr;
    instance->service_registered = false;
    instance->phase = HV_INSTANCE_EMPTY;
    return 0;
}

extern "C" int64_t syle_vmm_call(hv_instance *instance, uint64_t owner, uint64_t operation, uint64_t handle,
                                 uint64_t argument) {
    if (!instance)
        return -SYLE_GUEST_EPERM;
    if (!owner || owner != instance->vm.manager)
        return -SYLE_GUEST_EPERM;
    if (instance->transitioning)
        return -SYLE_GUEST_EBUSY;
    if (instance->phase == HV_INSTANCE_DRAINING)
        return -SYLE_GUEST_EQUARANTINED;
    if (instance->phase != HV_INSTANCE_ENABLED)
        return -SYLE_GUEST_ENOTSUP;
    return syle::vm_call_raw(instance->vm, owner, operation, handle, argument);
}

extern "C" bool hv_management_register(const guest_backend *backend, void *context,
                                       const hv_instance_resources *resources, void *resource_context) {
    return syle::management().initialize(1, backend, context, resources, resource_context);
}

extern "C" bool hv_management_bind(const guest_backend *backend, void *context) {
    return hv_management_register(backend, context, nullptr, nullptr) && hv_enable() == 0;
}

extern "C" bool hv_management_register_service(const hv_instance_service *service, void *context,
                                               const void **hv_identity) {
    return syle::management().register_service(service, context, hv_identity);
}

extern "C" int64_t hv_enable(void) {
    return syle::management().enable();
}

extern "C" int64_t hv_disable(void) {
    return syle::management().disable();
}

extern "C" int64_t hv_management_call(uint64_t operation, uint64_t handle, uint64_t argument) {
    return syle::management().call(1, operation, handle, argument);
}

extern "C" int64_t hv_management_exit(void) {
    return syle::management().exit_manager();
}

extern "C" bool hv_management_powered_off(void) {
    return syle::management().powered_off();
}
