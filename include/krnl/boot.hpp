#ifndef SYLE_KRNL_BOOT_HPP
#define SYLE_KRNL_BOOT_HPP

#include <cstdint>

struct syle_boot_info;

namespace krnl::boot {

    // Platform context handed off by krnl once PMM, page tables, framebuffer,
    // and ACPI are initialized. Upper layers consume this context without
    // krnl depending on hv/, hvpp/, or upper-layer runtime profiles.
    struct handoff_context final {
        const syle_boot_info *boot{};
        bool early_storage_configured{};
        [[noreturn]] void (*start_user)(const syle_boot_info *boot) noexcept {};
    };

    // Explicit upward boot handoff hooks (mirrors krnl::user::control_hooks).
    struct handoff_hooks final {
        void (*on_platform_ready)(const handoff_context &ctx) noexcept {};
    };

    void set_handoff_hooks(const handoff_hooks &hooks) noexcept;

}  // namespace krnl::boot

// Single explicit link-time upward handoff entry point implemented by the
// upper-layer assembly (e.g. hvpp/mach/host_boot.cpp or diagnostic harness).
extern "C" void krnl_boot_handoff(const krnl::boot::handoff_context *ctx) noexcept;

#endif /* SYLE_KRNL_BOOT_HPP */
