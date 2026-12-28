#ifndef SYLE_KRNL_USER_HPP
#define SYLE_KRNL_USER_HPP

#include <cstdint>

namespace krnl::user {

    // Explicit upward control-plane hooks registered by upper-layer VMM/mach.
    // Keeps krnl/user/ completely decoupled from hv/, hvpp/, and include/syle/hv.h.
    struct control_hooks final {
        int64_t (*enable)() noexcept {};
        int64_t (*call)(uint64_t op, uint64_t handle, uint64_t arg) noexcept {};
        int64_t (*on_exit)() noexcept {};
        int (*fallback_console_recv)() noexcept {};
    };

    void set_control_hooks(const control_hooks &hooks) noexcept;

}  // namespace krnl::user

#endif /* SYLE_KRNL_USER_HPP */
