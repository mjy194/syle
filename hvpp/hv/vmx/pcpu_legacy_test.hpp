#pragma once

#include "pcpu_legacy_session.hpp"

namespace syle::vmx {

    // Host test-only legacy guest-session helpers (never included by production TUs).
    struct pcpu_legacy_test_session : pcpu_legacy_session {
            static bool open_guest(lvh_context &state, const lvh_ops *ops, const vmx_guest_binding &guest,
                                   uint64_t rsp, uint64_t rip, sg_allocate_role_fn alloc = nullptr) noexcept {
                return pcpu::open_guest_session(state, ops, guest, rsp, rip, alloc);
            }
            static bool rebind_guest(lvh_context &state, const vmx_guest_binding &guest, uint64_t rsp,
                                     uint64_t rip, sg_allocate_role_fn alloc = nullptr) noexcept {
                return pcpu::rebind_guest(state, guest, rsp, rip, alloc);
            }
            static bool refresh_guest_host(lvh_context &state) noexcept {
                return pcpu::refresh_guest_host(state);
            }
            static bool rebind_guest_borrowed(lvh_context &state, const vmx_guest_binding &guest, uint64_t rsp,
                                              uint64_t rip, uint64_t borrowed_vmcs_pa) noexcept {
                return pcpu::rebind_guest_borrowed(state, guest, rsp, rip, borrowed_vmcs_pa);
            }
    };

}  // namespace syle::vmx
