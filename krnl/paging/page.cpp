#include "../../include/krnl/mem.hpp"

#include "../../include/syle/host_memory.h"

namespace krnl::mem::pgt {

    uint64_t root() noexcept {
        return paging_root();
    }

    bool is_wb(hpa pa) noexcept {
        return paging_page_rw_wb(pa.val) != 0;
    }

    krnl::ptr<std::byte> mmio(uint64_t pa, size_t len, cache mode) noexcept {
        if (mode != cache::uc && mode != cache::wc)
            return {};
        void *va = (mode == cache::wc) ? paging_map_mmio_wc(pa, len) : paging_map_mmio(pa, len);
        return krnl::ptr<std::byte>(reinterpret_cast<uintptr_t>(va));
    }

    krnl::ptr<std::byte> fb() noexcept {
        return krnl::ptr<std::byte>(reinterpret_cast<uintptr_t>(paging_framebuffer_virt()));
    }

    bool seal_code(hpa pa) noexcept {
        return paging_seal_code_page(pa.val) != 0;
    }

}  // namespace krnl::mem::pgt
