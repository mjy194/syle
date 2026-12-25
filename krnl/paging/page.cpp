#include "../../include/krnl/page.hpp"

#include "../../include/syle/host_memory.h"

namespace krnl::page {

    namespace {
        svc g_service{};
    }

    svc &ref() noexcept {
        return g_service;
    }

    uint64_t svc::root() const noexcept {
        return paging_root();
    }

    krnl::ptr<std::byte> svc::view(krnl::mem::hpa hpa) const noexcept {
        return krnl::ptr<std::byte>(reinterpret_cast<uintptr_t>(paging_phys_to_virt(hpa.value)));
    }

    mapping svc::map_mmio(phys_range range, cache caching) const noexcept {
        if (caching != cache::uc && caching != cache::wc)
            return {};
        const auto va = caching == cache::wc ? paging_map_mmio_wc(range.base, range.bytes)
                                             : paging_map_mmio(range.base, range.bytes);
        return {krnl::ptr<std::byte>(reinterpret_cast<uintptr_t>(va)), range, perm::rw, caching};
    }
    krnl::ptr<std::byte> svc::mmio(uint64_t hpa, size_t size) const noexcept {
        return map_mmio({hpa, size}, cache::uc).virtual_base;
    }
    krnl::ptr<std::byte> svc::mmio_wc(uint64_t hpa, size_t size) const noexcept {
        return map_mmio({hpa, size}, cache::wc).virtual_base;
    }

    krnl::ptr<std::byte> svc::framebuffer() const noexcept {
        return krnl::ptr<std::byte>(reinterpret_cast<uintptr_t>(paging_framebuffer_virt()));
    }

    bool svc::is_wb(krnl::mem::hpa hpa) const noexcept {
        return paging_page_rw_wb(hpa.value) != 0;
    }

    bool svc::seal_code(krnl::mem::hpa hpa) const noexcept {
        return paging_seal_code_page(hpa.value) != 0;
    }

    void svc::note_ap_start() const noexcept {
        paging_note_ap_start();
    }

    bool svc::ap_start_attempted() const noexcept {
        return paging_ap_start_attempted() != 0;
    }

}  // namespace krnl::page
