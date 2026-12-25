#ifndef SYLE_CORE_HV_HPP
#define SYLE_CORE_HV_HPP

#include "domain.hpp"
#include "hv_types.hpp"

namespace syle {

    class vmm;
    namespace detail { struct mmu_dispatch; }

    /* Instance lifetime owner, physical CPU/SMP execution root, and single factory
     * point for constructing the backend selected for a domain's VP. */
    class hv final {
        public:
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
                if (pcpu_id >= kHvMaxPcpus)
                    return hv_status::invalid_arg;
                if (_cpu_held[pcpu_id])
                    return hv_status::busy;
                // Block reentrant shutdown until activation or rollback completes.
                _cpu_held[pcpu_id] = true;
                bool retained = false;
                const auto status = _enable_pcpu(pcpu_id, retained);
                _cpu_held[pcpu_id] = status == hv_status::ok || retained;
                return status;
            }

            [[nodiscard]] hv_status disable_on_cpu(uint32_t pcpu_id) noexcept {
                if (!_ready || !_disable_pcpu)
                    return hv_status::invalid_state;
                if (pcpu_id >= kHvMaxPcpus)
                    return hv_status::invalid_arg;
                if (!_cpu_held[pcpu_id])
                    return hv_status::invalid_state;
                const auto status = _disable_pcpu(pcpu_id);
                if (status == hv_status::ok)
                    _cpu_held[pcpu_id] = false;
                return status;
            }

            // Host lifecycle calls are serialized by the management owner. A busy
            // close leaves dispatch and the generation intact for cleanup retries.
            [[nodiscard]] hv_status shutdown_backend() noexcept {
                if (_resources_owned || _active_mems || has_enabled_cpu())
                    return hv_status::busy;
                retire_dispatch();
                return hv_status::ok;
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
            [[nodiscard]] hv_status create_domain(syle::domain &domain, const hv_cpu_controls &controls) noexcept;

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
            void retire_dispatch() noexcept {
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

            [[nodiscard]] bool has_enabled_cpu() const noexcept {
                for (bool active : _cpu_held)
                    if (active)
                        return true;
                return false;
            }

            friend class vmm;
            friend class domain;
            friend struct detail::domain_core_test_access;
            using cpu_factory_fn = hv_status (*)(void *, uint32_t, uint64_t, bool, const host_ops &) noexcept;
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
            [[nodiscard]] static hv_status make_cpu_impl(void *storage, uint32_t vcpu_id, uint64_t root_token,
                                                         bool memory_valid, const host_ops &host) noexcept;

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
            hv_status (*_enable_pcpu)(uint32_t, bool &) noexcept {};
            hv_status (*_disable_pcpu)(uint32_t) noexcept {};
            cpu_factory_fn _cpu_factory{};
            const detail::mmu_dispatch *_mmu_dispatch{};
            uint64_t _backend_epoch{};
            // Includes failed explicit enables whose rollback must be retried.
            // Host-managed sessions use _resources_owned.
            bool _cpu_held[kHvMaxPcpus]{};
            uint32_t _active_mems{};
            bool _ready{};
    };

}  // namespace syle
#endif
