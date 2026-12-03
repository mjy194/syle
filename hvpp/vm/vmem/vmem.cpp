#include "vmem.hpp"

namespace syle {
    vmem::~vmem() noexcept {
        if (!closed())
            __builtin_trap();
    }

    bool vmem::try_close() noexcept {
        return close_regions();
    }

    bool vmem::closed() const noexcept {
        if (_region_busy || !_ept->closed())
            return false;
        for (size_t i = 0; i < _capacity; ++i)
            if (_regions[i].occupied)
                return false;
        return true;
    }
}  // namespace syle
