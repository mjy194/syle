#ifndef SYLE_KRNL_DEVICES_INTERNAL_HPP
#define SYLE_KRNL_DEVICES_INTERNAL_HPP

#include "../../include/krnl/dev.hpp"
#include "../../include/syle/boot.h"

namespace krnl::dev {

    // Internal boot registration hook for framebuffer metadata.
    // Kept internal to krnl/devices/ so include/krnl/dev.hpp never leaks boot.h.
    void register_fb(const syle_framebuffer &raw, krnl::ptr<std::byte> va = {}) noexcept;

}  // namespace krnl::dev

#endif /* SYLE_KRNL_DEVICES_INTERNAL_HPP */
