#include "legacy_bridge.hpp"

#include <cstddef>
#include <new>

#include "../../hv/core/instance.h"

namespace syle {

    namespace {
        alignas(vmm) constinit std::byte management_storage[sizeof(vmm)]{};
        constinit vmm *management_instance{};
    }  // namespace

    vmm &management() noexcept {
        if (!management_instance)
            management_instance = ::new (management_storage) vmm(1);
        return *management_instance;
    }

}  // namespace syle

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
