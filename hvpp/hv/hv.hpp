#ifndef SYLE_CORE_HV_HPP
#define SYLE_CORE_HV_HPP

#include "mmu.hpp"
#include "detail/hv_backend.hpp"
#include "hvm.hpp"
#include "hv_types.hpp"

namespace syle {

    class vmm;

    /* Instance lifetime owner, physical CPU/SMP execution root, and single factory
     * point (make_cpu) where the concrete hv_backend template is instantiated. */
    class hv final {
        public:
            using mmu = hv_mmu;
            using mmu_rc = hv_mmu_rc;
            using mmu_map = hv_mmu_map;
            using mmu_ops = hv_mmu_ops;
            using phys_ext = hv_phys_ext;
            using cpu_factory_fn = hv_status (*)(hvcpu_slot &, uint32_t, hvmem &, const host_ops &) noexcept;

            hv() noexcept = default;
            ~hv() noexcept;
            hv(const hv &) = delete;
            hv &operator=(const hv &) = delete;
            hv(hv &&) = delete;
            hv &operator=(hv &&) = delete;

            /* Probe capabilities for a specific hardware backend. */
            template <detail::hv_backend Backend>
            [[nodiscard]] static hv_status probe(hv_caps &caps) noexcept {
                return Backend::probe(caps);
            }

            /* Platform diagnostic capability probe (vendor-neutral kernel entry). */
            static void probe_platform() noexcept;

            /* Unified host/backend initialization (binds Backend's driver, MMU, and make_cpu factory). */
            template <detail::hv_backend Backend>
            [[nodiscard]] hv_status init_backend(const host_ops &ops) noexcept {
                if (_ready)
                    return hv_status::busy;
                hv_caps probed{};
                const auto st = Backend::probe(probed);
                if (st != hv_status::ok)
                    return st;
                const uint64_t epoch = allocate_backend_epoch();
                if (epoch == 0)
                    return hv_status::invalid_state;
                probed.vendor = Backend::vendor;
                probed.has_iommu = ops.iommu.valid();
                if (ops.smp.pcpu_count)
                    probed.max_pcpus = ops.smp.pcpu_count(ops.smp.ctx);

                _host_ops = ops;
                _caps = probed;
                if (probed.has_iommu)
                    _iommu = &_host_ops.iommu;
                _enable_pcpu = &Backend::enable_pcpu;
                _disable_pcpu = &Backend::disable_pcpu;
                _cpu_factory = &hv::make_cpu_impl<Backend>;
                _mmu_dispatch = detail::make_mmu_dispatch<Backend>();
                _backend_epoch = epoch;
                _ready = true;
                return hv_status::ok;
            }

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

            [[nodiscard]] const detail::mmu_dispatch &mmu_dispatch() const noexcept {
                return _mmu_dispatch;
            }

            /* Acquire a managed domain before the host supplies page-table backing. */
            [[nodiscard]] hv_status make_vm(hvm &domain, const hv_cpu_controls &controls) noexcept;

            /* Single runtime factory point: constructs the active backend's hvcpu_impl in-place inside slot. */
            [[nodiscard]] hv_status make_cpu(hvcpu_slot &slot, uint32_t vcpu_id, hvmem &mem) const noexcept {
                if (!_ready || !_cpu_factory)
                    return hv_status::invalid_state;
                if (!mem.bound_to(*this))
                    return hv_status::invalid_arg;
                if (!mem.accepts_vcpu())
                    return hv_status::invalid_state;
                return _cpu_factory(slot, vcpu_id, mem, _host_ops);
            }

            /* Direct typed factory bound to this hv instance and active backend generation. */
            template <detail::hv_backend Backend>
            [[nodiscard]] hv_status make_cpu_as(hvcpu_slot &slot, uint32_t vcpu_id, hvmem &mem) const noexcept {
                if (!_ready || _cpu_factory != &hv::make_cpu_impl<Backend>)
                    return hv_status::invalid_state;
                if (!mem.bound_to(*this))
                    return hv_status::invalid_arg;
                if (!mem.accepts_vcpu())
                    return hv_status::invalid_state;
                return make_cpu_impl<Backend>(slot, vcpu_id, mem, _host_ops);
            }

            [[nodiscard]] static hv_status destroy_cpu(hvcpu_slot &slot, hvmem &mem) noexcept {
                return slot.destroy(mem);
            }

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

            template <detail::hv_backend Backend>
            [[nodiscard]] static hv_status make_cpu_impl(hvcpu_slot &slot, uint32_t vcpu_id, hvmem &mem, const host_ops &host) noexcept {
                using Impl = detail::hvcpu_impl<Backend>;
                static_assert(sizeof(Impl) <= sizeof(slot._storage), "hvcpu_slot too small for backend");
                static_assert(alignof(Impl) <= alignof(hvcpu_slot), "hvcpu_slot alignment insufficient");

                if (slot._occupied)
                    return hv_status::busy;
                if (!mem.acquire_vcpu())
                    return hv_status::no_memory;
                auto *impl = new (slot._storage, detail::placement_tag{}) Impl();
                if (static_cast<const void *>(static_cast<const hvcpu *>(impl)) !=
                    static_cast<const void *>(slot._storage)) {
                    impl->~Impl();
                    mem.release_vcpu();
                    return hv_status::hw_fault;
                }
                const auto st = impl->init_backend(vcpu_id, mem, host);
                if (st != hv_status::ok) {
                    impl->~Impl();
                    mem.release_vcpu();
                    return st;
                }
                slot._mem_id = reinterpret_cast<uintptr_t>(&mem);
                slot._occupied = true;
                return hv_status::ok;
            }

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
            detail::mmu_dispatch _mmu_dispatch{};
            uint64_t _backend_epoch{};
            uint32_t _active_mems{};
            bool _ready{};
    };

    inline bool hvmem::bound_to(const hv &host) const noexcept {
        return valid() && host.is_ready() &&
               _owner_id == reinterpret_cast<uintptr_t>(&host) && _owner_epoch != 0 &&
               _owner_epoch == host.backend_epoch();
    }

}  // namespace syle
#endif
