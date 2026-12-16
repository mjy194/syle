#ifndef SYLE_CORE_HV_HPP
#define SYLE_CORE_HV_HPP

#include "hvm.hpp"
#include "hv_types.hpp"

namespace syle {

    class vmm;
    class hvmem;
    class hvcpu_slot;
    namespace detail { struct mmu_dispatch; }

    /* Instance lifetime owner, physical CPU/SMP execution root, and single factory
     * point (make_cpu) where the concrete hv_backend template is instantiated. */
    class hv final {
        public:
            using cpu_factory_fn = hv_status (*)(hvcpu_slot &, uint32_t, hvmem &, const host_ops &) noexcept;

            hv() noexcept = default;
            ~hv() noexcept;
            hv(const hv &) = delete;
            hv &operator=(const hv &) = delete;
            hv(hv &&) = delete;
            hv &operator=(hv &&) = delete;

            /* Probe capabilities for a specific hardware backend. */
            template <class Backend>
            [[nodiscard]] static hv_status probe(hv_caps &caps) noexcept {
                return Backend::probe(caps);
            }

            /* Platform diagnostic capability probe (vendor-neutral kernel entry). */
            static void probe_platform() noexcept;

            /* In-tree typed backend installation; instantiated by the native adapter. */
            template <class Backend>
            [[nodiscard]] hv_status init_backend(const host_ops &ops) noexcept;

            [[nodiscard]] hv_status enable_on_cpu(uint32_t pcpu_id) noexcept {
                if (!_ready || !_enable_pcpu)
                    return hv_status::invalid_state;
                return _enable_pcpu(pcpu_id);
            }

            [[nodiscard]] hv_status disable_on_cpu(uint32_t pcpu_id) noexcept {
                if (!_ready || !_disable_pcpu)
                    return hv_status::invalid_state;
                return _disable_pcpu(pcpu_id);
            }

            void shutdown_backend() noexcept {
                _ready = false;
                _enable_pcpu = nullptr;
                _disable_pcpu = nullptr;
                _cpu_factory = nullptr;
                _mmu_dispatch = {};
                _caps = {};
                if (_iommu == &_host_ops.iommu)
                    _iommu = nullptr;
                _host_ops = {};
            }

            [[nodiscard]] bool is_ready() const noexcept {
                return _ready;
            }

            [[nodiscard]] uint64_t backend_epoch() const noexcept {
                return _ready ? _backend_epoch : 0u;
            }

            [[nodiscard]] uint32_t active_mems() const noexcept {
                return _active_mems;
            }

            [[nodiscard]] const hv_caps &caps() const noexcept {
                return _caps;
            }

            [[nodiscard]] const host_ops &host() const noexcept {
                return _host_ops;
            }

            /* Acquire a managed domain before the host supplies page-table backing. */
            [[nodiscard]] hv_status make_vm(hvm &domain, const hv_cpu_controls &controls) noexcept;

            /* Single runtime factory point: constructs the active backend's hvcpu_impl in-place inside slot. */
            [[nodiscard]] hv_status make_cpu(hvcpu_slot &slot, uint32_t vcpu_id, hvmem &mem) const noexcept;

            /* In-tree typed factory bound to this hv instance and active backend generation. */
            template <class Backend>
            [[nodiscard]] hv_status make_cpu_as(hvcpu_slot &slot, uint32_t vcpu_id, hvmem &mem) const noexcept;

            [[nodiscard]] static hv_status destroy_cpu(hvcpu_slot &slot, hvmem &mem) noexcept;

            [[nodiscard]] hv_vendor vendor() const noexcept {
                return _ready ? _caps.vendor : hv_vendor::unknown;
            }

            [[nodiscard]] bool bind_iommu(const iommu_ops *ops) noexcept {
                if (!ops || !ops->map_dma || !ops->unmap_dma || !ops->flush_iotlb)
                    return false;
                if (_iommu)
                    return _iommu == ops;
                _iommu = ops;
                return true;
            }

            [[nodiscard]] const iommu_ops *iommu() const noexcept {
                return _iommu;
            }

        private:
            friend class vmm;
            friend class hvmem;
            [[nodiscard]] const detail::mmu_dispatch &mmu_dispatch() const noexcept;

            [[nodiscard]] int64_t acquire() noexcept;
            [[nodiscard]] int64_t release() noexcept;
            [[nodiscard]] bool accepts_service(const hv_instance_service *, void *) const noexcept;
            [[nodiscard]] bool register_service(const hv_instance_service *, void *) noexcept;
            void reset() noexcept;
            [[nodiscard]] static uint64_t allocate_backend_epoch() noexcept;
            [[nodiscard]] bool acquire_stage2_root() noexcept {
                if (_active_mems == UINT32_MAX)
                    return false;
                ++_active_mems;
                return true;
            }

            void release_stage2_root() noexcept {
                if (_active_mems == 0)
                    __builtin_trap();
                --_active_mems;
            }

            template <class Backend>
            [[nodiscard]] static hv_status make_cpu_impl(hvcpu_slot &slot, uint32_t vcpu_id, hvmem &mem,
                                                         const host_ops &host) noexcept;

            [[nodiscard]] void *service_context() const noexcept {
                return _service_registered ? _service_context : nullptr;
            }

            hv_instance_resources _resources{};
            void *_resource_context{};
            bool _resources_owned{};
            hv_instance_service _service{};
            void *_service_context{};
            bool _service_registered{};
            const iommu_ops *_iommu{};
            host_ops _host_ops{};
            hv_caps _caps{};
            hv_status (*_enable_pcpu)(uint32_t) noexcept {};
            hv_status (*_disable_pcpu)(uint32_t) noexcept {};
            cpu_factory_fn _cpu_factory{};
            const detail::mmu_dispatch *_mmu_dispatch{};
            uint64_t _backend_epoch{};
            uint32_t _active_mems{};
            bool _ready{};
    };

}  // namespace syle
#endif
