#ifndef SYLE_COMPAT_LEGACY_BRIDGE_HPP
#define SYLE_COMPAT_LEGACY_BRIDGE_HPP

#include "../vmm.hpp"

namespace syle {
    /* Internal C ABI composition root; isolated from core vmm/vm/hv headers. */
    vmm &management() noexcept;
}  // namespace syle

#endif
