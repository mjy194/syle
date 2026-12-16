#include <hv/hv.hpp>
#include <hv/hvcpu.hpp>

#include <new>
#include <type_traits>
#include "detail/backend_contract.hpp"
#include "hvcpu_scalar_io.hpp"
#include "vmx/nested/l2_config.hpp"

namespace syle {

    const detail::mmu_dispatch &hv::mmu_dispatch() const noexcept {
        static constinit const detail::mmu_dispatch empty{};
        return _mmu_dispatch ? *_mmu_dispatch : empty;
    }

    hv_status hvcpu::run_with_io(hv_exit &out) noexcept {
        const auto ready = io_state().admission();
        if (ready != hv_status::ok)
            return ready;
        const auto st = run(out);
        if (st != hv_status::ok)
            return st;
        return io_state().prepare(out, nested_l2_active(),
                           [this](hv_gprs &r) noexcept { return get_regs(r); });
    }

    hv_status hvcpu::complete_io(hv_io_id id, hv_io_reply reply) noexcept {
        return io_state().complete(id, reply, [this](hv_gprs &r) noexcept { return get_regs(r); },
                            [this](const hv_gprs &r) noexcept { return set_regs(r); });
    }

    bool hvcpu::io_pending() const noexcept { return io_state().pending(); }

    hvcpu::hvcpu() noexcept {
        using io = detail::scalar_io::retirement;
        static_assert(sizeof(io) <= sizeof(_io_storage) && alignof(io) <= 8);
        static_assert(std::is_trivially_destructible_v<io>);
        ::new (_io_storage) io{};
    }

    detail::scalar_io::retirement &hvcpu::io_state() noexcept {
        return *__builtin_launder(reinterpret_cast<detail::scalar_io::retirement *>(_io_storage));
    }

    const detail::scalar_io::retirement &hvcpu::io_state() const noexcept {
        return *__builtin_launder(reinterpret_cast<const detail::scalar_io::retirement *>(_io_storage));
    }

    detail::nested_l2_register_view detail::nested_l2_registers(const hv_nested_l2_config &cfg) noexcept {
        return {cfg.gprs, cfg.sregs};
    }

    hv_status hvcpu::sync_nested_l2_vmcs(uint64_t l2_exec_vmcs_pa, const hv_gprs &gprs,
                                         const hv_sregs &sregs) noexcept {
        hv_nested_l2_config cfg{};
        cfg.gprs = gprs;
        cfg.sregs = sregs;
        cfg.cr0_read_shadow = sregs.cr0;
        cfg.cr4_read_shadow = sregs.cr4;
        return sync_nested_l2_vmcs_config(l2_exec_vmcs_pa, cfg);
    }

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

    bool hv::accepts_service(const hv_instance_service *service, void *context) const noexcept {
        return service && service->drain &&
               (!_service_registered || (_service.drain == service->drain && _service_context == context));
    }

    bool hv::register_service(const hv_instance_service *service, void *context) noexcept {
        if (!accepts_service(service, context))
            return false;
        if (_service_registered)
            return true;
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
        _iommu = nullptr;
        _ready = false;
        _enable_pcpu = nullptr;
        _disable_pcpu = nullptr;
        _cpu_factory = nullptr;
        _mmu_dispatch = {};
        _caps = {};
        _host_ops = {};
    }

}  // namespace syle
