#include "hv.hpp"

namespace syle {

    namespace {
        constinit uint64_t next_hv_backend_epoch = 0;
    }  // namespace

    hv::~hv() noexcept {
        if (_resources_owned || _service_registered || _active_mems != 0)
            __builtin_trap();
    }

    uint64_t hv::allocate_backend_epoch() noexcept {
        uint64_t current = __atomic_load_n(&next_hv_backend_epoch, __ATOMIC_RELAXED);
        for (;;) {
            if (current == UINT64_MAX)
                return 0u;
            const uint64_t next = current + 1u;
            if (__atomic_compare_exchange_n(&next_hv_backend_epoch, &current, next, false, __ATOMIC_RELAXED,
                                            __ATOMIC_RELAXED)) {
                return next;
            }
        }
    }



    int64_t hv::acquire() noexcept {
        if (!_resources.acquire)
            return 0;
        /* A callback can acquire partially before reporting failure. Ownership is
         * recorded first and remains set until an explicit release succeeds. */
        _resources_owned = true;
        return _resources.acquire(_resource_context) ? -SYLE_HV_EQUARANTINED : 0;
    }

    int64_t hv::release() noexcept {
        if (_service_registered && _service.drain(_service_context))
            return -SYLE_HV_EQUARANTINED;
        if (_resources_owned) {
            if (_resources.release(_resource_context))
                return -SYLE_HV_EQUARANTINED;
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
        reset_lanes();
        _backend = nullptr;
        _iommu = nullptr;
        _ready = false;
        _enable_pcpu = nullptr;
        _disable_pcpu = nullptr;
        _cpu_factory = nullptr;
        _mmu_dispatch = {};
        _caps = {};
        _host_ops = {};
    }

    namespace {
        constinit hv_lane_gate active_lane_gate{};
    }  // namespace

    void register_hv_lane_gate(const hv_lane_gate &gate) noexcept {
        active_lane_gate = gate;
    }

}  // namespace syle

extern "C" bool syle_hv_read_lane(uint32_t lane, uint32_t field, uint64_t *out) {
    return out && syle::active_lane_gate.read &&
           syle::active_lane_gate.read(syle::active_lane_gate.context, lane, field, out);
}

extern "C" bool syle_hv_write_lane(uint32_t lane, uint32_t field, uint64_t value) {
    return syle::active_lane_gate.write &&
           syle::active_lane_gate.write(syle::active_lane_gate.context, lane, field, value);
}
