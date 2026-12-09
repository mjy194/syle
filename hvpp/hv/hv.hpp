#ifndef SYLE_CORE_HV_HPP
#define SYLE_CORE_HV_HPP

#include "abi/instance.h"
#include "backend_ops.hpp"
#include "host/host_lane.h"
#include "mmu.hpp"

namespace syle {

    class vmm;

    struct hv_lane_gate {
            void *context{};
            bool (*read)(void *, host_lane_id, uint32_t, uint64_t *) noexcept {};
            bool (*write)(void *, host_lane_id, uint32_t, uint64_t) noexcept {};
    };

    void register_hv_lane_gate(const hv_lane_gate &gate) noexcept;

    /* Instance lifetime owner. Physical CPU/VMX and memory implementations remain
     * behind stable C callbacks while their owning orchestration is migrated. */
    class hv final {
        public:
            using mmu = hv_mmu;
            using mmu_rc = hv_mmu_rc;
            using mmu_map = hv_mmu_map;
            using mmu_ops = hv_mmu_ops;
            using phys_ext = hv_phys_ext;

            hv() noexcept = default;
            ~hv() noexcept;
            hv(const hv &) = delete;
            hv &operator=(const hv &) = delete;
            hv(hv &&) = delete;
            hv &operator=(hv &&) = delete;

            [[nodiscard]] host_lane_pool &lanes() noexcept {
                return _lanes;
            }

            [[nodiscard]] const host_lane_pool &lanes() const noexcept {
                return _lanes;
            }

            [[nodiscard]] bool bind_backend(const hv_backend_ops *ops) noexcept {
                if (!ops || ops->vendor == hv_vendor::unknown || !ops->encode_field)
                    return false;
                if (_backend)
                    return _backend == ops;
                _backend = ops;
                return true;
            }

            [[nodiscard]] const hv_backend_ops *backend() const noexcept {
                return _backend;
            }

            [[nodiscard]] hv_vendor vendor() const noexcept {
                return _backend ? _backend->vendor : hv_vendor::unknown;
            }

        private:
            friend class vmm;
            [[nodiscard]] int64_t acquire() noexcept;
            [[nodiscard]] int64_t release() noexcept;
            [[nodiscard]] bool register_service(const hv_instance_service *, void *) noexcept;
            void reset() noexcept;

            [[nodiscard]] void *service_context() const noexcept {
                return _service_registered ? _service_context : nullptr;
            }

            hv_instance_resources _resources{};
            void *_resource_context{};
            bool _resources_owned{};
            hv_instance_service _service{};
            void *_service_context{};
            bool _service_registered{};
            host_lane_pool _lanes{};
            const hv_backend_ops *_backend{};
    };

}  // namespace syle
#endif
