#pragma once

#include "pcpu.hpp"

namespace syle::vmx {

    // Production compatibility bridge for the extern "C" lvh_* session shims,
    // keeping caller-owned lvh_context operations off pcpu's public surface.
    struct pcpu_legacy_session {
            static bool open(lvh_context &state, const lvh_ops *ops) noexcept {
                return pcpu::open_session(state, ops);
            }
            static bool detach_vmcs(lvh_context &state) noexcept {
                return pcpu::detach_session_vmcs(state);
            }
            static bool release_vmcs(lvh_context &state) noexcept {
                return pcpu::release_session_vmcs(state);
            }
            static bool quiesce(lvh_context &state) noexcept {
                return pcpu::quiesce_session(state);
            }
            static bool close(lvh_context &state, bool (*barrier)(void *) = nullptr,
                              void *context = nullptr) noexcept {
                return pcpu::close_session(state, barrier, context);
            }
    };

}  // namespace syle::vmx
