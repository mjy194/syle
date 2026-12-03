#include "hv.hpp"

namespace syle {

hv::~hv() noexcept {
    if (_resources_owned || _service_registered) __builtin_trap();
}

hv::view hv::state() noexcept {
    return {_resources, _resource_context, _resources_owned,
            _service, _service_context, _service_registered};
}

hv::view hv::legacy_state(hv_instance& instance) noexcept {
    return {instance.resources, instance.resource_context, instance.resources_owned,
            instance.service, instance.service_context, instance.service_registered};
}

int64_t hv::acquire(view state) noexcept {
    if (!state._resources.acquire) return 0;
    /* A callback can acquire partially before reporting failure. Ownership is
     * recorded first and remains set until an explicit release succeeds. */
    state._resources_owned = true;
    return state._resources.acquire(state._resource_context) ? -SYLE_GUEST_EQUARANTINED : 0;
}

int64_t hv::release(view state) noexcept {
    if (state._service_registered && state._service.drain(state._service_context))
        return -SYLE_GUEST_EQUARANTINED;
    if (state._resources_owned) {
        if (state._resources.release(state._resource_context)) return -SYLE_GUEST_EQUARANTINED;
        state._resources_owned = false;
    }
    return 0;
}

bool hv::register_service(view state, const hv_instance_service* service,
                          void* context) noexcept {
    if (!service || !service->drain) return false;
    if (state._service_registered)
        return state._service.drain == service->drain && state._service_context == context;
    state._service = *service;
    state._service_context = context;
    state._service_registered = true;
    return true;
}

void hv::reset(view state) noexcept {
    state._resources = {};
    state._resource_context = nullptr;
    state._service = {};
    state._service_context = nullptr;
    state._service_registered = false;
}

} // namespace syle
