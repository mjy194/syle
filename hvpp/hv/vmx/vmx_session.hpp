#pragma once
#include "../../../hv/arch/x86/vmx/host.h"
#include "../abi/page_allocator.h"

namespace syle::vmx {
    // Trusted boot/platform input; callbacks are synchronous and must not reenter.
    // The backing inventory includes RAM, ROM and translation pages. It remains
    // immutable for this operation. No OS identity or memory layout reaches VMX.
    struct vmx_guest_binding {
            const void *context;
            uint64_t eptp;
            bool (*owns_page)(const void *, uint64_t);
            bool (*prepare)(const void *, const lvp_caps *, lvp_plan *);
    };

    // Hardware lifecycle over the resident ABI record. No implicit teardown:
    // failed hardware operations retain ownership for an explicit retry.
    class vmx_session final {
        public:
            explicit vmx_session(lvh_context &state) noexcept : _state(state) {}

            vmx_session(const vmx_session &) = delete;
            vmx_session &operator=(const vmx_session &) = delete;
            bool open_cpu(const lvh_ops *ops) noexcept;
            bool open(const lvh_ops *, const vmx_guest_binding &, uint64_t rsp, uint64_t rip,
                      sg_allocate_role_fn allocate = nullptr) noexcept;
            bool rebind(const vmx_guest_binding &, uint64_t rsp, uint64_t rip,
                        sg_allocate_role_fn allocate = nullptr) noexcept;
            bool refresh_host() noexcept;
            bool rebind_borrowed(const vmx_guest_binding &, uint64_t rsp, uint64_t rip,
                                 uint64_t borrowed_vmcs_pa) noexcept;
            bool detach_vmcs() noexcept;
            bool release_vmcs() noexcept;
            bool quiesce() noexcept;
            bool close(bool (*barrier)(void *) = nullptr, void *context = nullptr) noexcept;

        private:
            bool allocate_region(const vmx_guest_binding &, uint64_t &, sg_memory_role, sg_allocate_role_fn) noexcept;
            lvh_context &_state;
    };
}  // namespace syle::vmx
