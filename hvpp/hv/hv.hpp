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
    hv(const hv&) = delete;
    hv& operator=(const hv&) = delete;
    hv(hv&&) = delete;
    hv& operator=(hv&&) = delete;

private:
    friend class vmm;
    struct view {
        hv_instance_resources& _resources;
        void*& _resource_context;
        bool& _resources_owned;
        hv_instance_service& _service;
        void*& _service_context;
        bool& _service_registered;
    };
    [[nodiscard]] view state() noexcept;
    [[nodiscard]] static view legacy_state(hv_instance&) noexcept;
    [[nodiscard]] static int64_t acquire(view) noexcept;
    [[nodiscard]] static int64_t release(view) noexcept;
    [[nodiscard]] static bool register_service(view, const hv_instance_service*,
                                               void*) noexcept;
    static void reset(view) noexcept;

    hv_instance_resources _resources{};
    void* _resource_context{};
    bool _resources_owned{};
    hv_instance_service _service{};
    void* _service_context{};
    bool _service_registered{};
};

} // namespace syle
#endif
