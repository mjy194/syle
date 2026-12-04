#pragma once
#include "../../../hv/linux_vcpu_backend.h"

namespace syle {
    // Borrowed resident CPU record. Bind fixes CPU identity; caller provides
    // pinning/exclusion and releases all VMX resources before retiring the record.
    class vmx_cpu_binding final {
        public:
            explicit vmx_cpu_binding(lvb_context &state) noexcept : _state(state) {}

            vmx_cpu_binding(const vmx_cpu_binding &) = delete;
            vmx_cpu_binding &operator=(const vmx_cpu_binding &) = delete;
            bool bind(const sg_memory_ops *, lvh_ops *, bool owned, bool ap) noexcept;
            static bool is_owner(const lvb_context *) noexcept;

        private:
            lvb_context &_state;
    };
}  // namespace syle
