#include "hv.hpp"

namespace syle {

    hv::~hv() noexcept {
        if (_resources_owned || _service_registered)
            __builtin_trap();
    }

    int64_t hv::acquire() noexcept {
        if (!_resources.acquire)
            return 0;
        /* A callback can acquire partially before reporting failure. Ownership is
         * recorded first and remains set until an explicit release succeeds. */
        _resources_owned = true;
        return _resources.acquire(_resource_context) ? -SYLE_GUEST_EQUARANTINED : 0;
    }

    int64_t hv::release() noexcept {
        if (_service_registered && _service.drain(_service_context))
            return -SYLE_GUEST_EQUARANTINED;
        if (_resources_owned) {
            if (_resources.release(_resource_context))
                return -SYLE_GUEST_EQUARANTINED;
            _resources_owned = false;
        }
        return 0;
    }

    bool hv::register_service(const hv_instance_service *service, void *context) noexcept {
        if (!service || !service->drain)
            return false;
        if (_service_registered)
            return _service.drain == service->drain && _service_context == context;
        _service = *service;
        _service_context = context;
        _service_registered = true;
        return true;
    }

    void hv::reset() noexcept {
        _resources = {};
        _resource_context = nullptr;
        _service = {};
        _service_context = nullptr;
        _service_registered = false;
        _lanes.reset();
        _backend = nullptr;
    }

}  // namespace syle
