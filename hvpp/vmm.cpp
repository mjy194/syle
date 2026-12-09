#include <cstddef>
#include <new>
#include "../hv/core/instance.h"
#include "vmm.hpp"

#include "support/busy_scope.hpp"

namespace syle {

    vmm::vmm(uint64_t bootstrap_manager) noexcept {
        _vm._state.manager = bootstrap_manager;
    }

    vmm::~vmm() noexcept {
        if (_phase != HV_INSTANCE_EMPTY || _transitioning)
            __builtin_trap();
    }

    bool vmm::initialize(uint64_t owner, const guest_backend *backend, void *context,
                         const hv_instance_resources *resources, void *resource_context) noexcept {
        if (_manager_closed || _phase != HV_INSTANCE_EMPTY || _transitioning || _hv._resources_owned ||
            _hv._service_registered || !owner || !backend || !backend->prepare || !backend->start || !backend->stop ||
            !backend->release || (resources && (!resources->acquire || !resources->release)))
            return false;
        uint64_t generation = _vm._state.generation;
        _vm.initialize(owner, backend, context);
        _vm._state.generation = generation;
        _hv._resources = resources ? *resources : hv_instance_resources{};
        _hv._resource_context = resource_context;
        _phase = HV_INSTANCE_DISABLED;
        return true;
    }

    int64_t vmm::enable() noexcept {
        if (_transitioning || _vm._state.busy)
            return -SYLE_GUEST_EBUSY;
        if (_phase == HV_INSTANCE_DRAINING)
            return -SYLE_GUEST_EQUARANTINED;
        if (_phase == HV_INSTANCE_EMPTY)
            return -SYLE_GUEST_ENOTSUP;
        if (_phase == HV_INSTANCE_ENABLED)
            return 0;
        if (_hv._resources.acquire) {
            int64_t result;
            {
                detail::busy_scope busy(_transitioning);
                result = _hv.acquire();
            }
            if (result) {
                _phase = HV_INSTANCE_DRAINING;
                return result;
            }
        }
        _phase = HV_INSTANCE_ENABLED;
        return 0;
    }

    int64_t vmm::disable() noexcept {
        if (_transitioning || _vm._state.busy)
            return -SYLE_GUEST_EBUSY;
        if (_phase == HV_INSTANCE_EMPTY || (_phase == HV_INSTANCE_DISABLED && !_hv._service_registered))
            return 0;
        detail::busy_scope busy(_transitioning);
        _phase = HV_INSTANCE_DRAINING;
        int64_t result = _vm.call(_vm._state.manager, SYLE_GUEST_REAP, 0, 0);
        if (!result) {
            for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i)
                if (_vm.cpu(i))
                    return -SYLE_GUEST_EQUARANTINED;
        }
        if (!result)
            result = _hv.release();
        if (!result)
            _phase = HV_INSTANCE_DISABLED;
        return result;
    }

    int64_t vmm::shutdown() noexcept {
        const auto result = disable();
        if (result)
            return result;
        uint64_t generation = _vm._state.generation;
        _vm._state = {};
        _vm._state.generation = generation;
        _hv.reset();
        _phase = HV_INSTANCE_EMPTY;
        if (auto *b = _memory.get())
            b->_logical = nullptr;
        if (!_vm.unbind_memory())
            __builtin_trap();
        _memory.reset();
        return 0;
    }

    int64_t vmm::call(uint64_t owner, uint64_t operation, uint64_t handle, uint64_t argument) noexcept {
        if (!owner || owner != _vm._state.manager)
            return -SYLE_GUEST_EPERM;
        if (_transitioning)
            return -SYLE_GUEST_EBUSY;
        if (_phase == HV_INSTANCE_DRAINING)
            return -SYLE_GUEST_EQUARANTINED;
        if (_phase != HV_INSTANCE_ENABLED)
            return -SYLE_GUEST_ENOTSUP;
        return _vm.call(owner, operation, handle, argument);
    }

    int64_t vmm::exit_manager() noexcept {
        if (_manager_closed)
            return -SYLE_GUEST_EPERM;
        int64_t result = shutdown();
        if (!result)
            _manager_closed = true;
        return result;
    }

    bool vmm::powered_off() const noexcept {
        return _phase == HV_INSTANCE_ENABLED && _vm._state.state == SYLE_GUEST_POWERED_OFF;
    }

    bool vmm::register_service(const hv_instance_service *service, void *context, const void **hv_identity) noexcept {
        if (!hv_identity || _manager_closed || _transitioning ||
            (_phase != HV_INSTANCE_ENABLED && _phase != HV_INSTANCE_DISABLED))
            return false;
        if (!_hv.register_service(service, context))
            return false;
        *hv_identity = &_hv;
        return true;
    }

}  // namespace syle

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

    vmm *register_machine(const guest_backend &backend, void *context,
                          const hv_instance_resources &resources, void *resource_context) noexcept {
        auto &root = management();
        return root.initialize(1, &backend, context, &resources, resource_context) ? &root : nullptr;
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

extern "C" bool syle_hv_read_lane(uint32_t lane, uint32_t field, uint64_t *out) {
    return out && syle::management().read_lane(lane, field, *out);
}

extern "C" bool syle_hv_write_lane(uint32_t lane, uint32_t field, uint64_t value) {
    return syle::management().write_lane(lane, field, value);
}
