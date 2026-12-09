#include "vmem.hpp"

namespace syle {
    vmem::~vmem() noexcept {
        if (!closed())
            __builtin_trap();
    }

    bool vmem::try_close() noexcept {
        return close_regions();
    }

}  // namespace syle
