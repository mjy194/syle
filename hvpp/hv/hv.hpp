#ifndef SYLE_CORE_HV_HPP
#define SYLE_CORE_HV_HPP

#include "../../hv/core/instance.h"

namespace syle {

    class vmm;

    /* Instance lifetime owner. Physical CPU/VMX and memory implementations remain
     * behind stable C callbacks while their owning orchestration is migrated. */
    class hv final {
        public:
            hv() noexcept = default;
            ~hv() noexcept;
            hv(const hv &) = delete;
            hv &operator=(const hv &) = delete;
            hv(hv &&) = delete;
            hv &operator=(hv &&) = delete;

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
    };

}  // namespace syle
#endif
