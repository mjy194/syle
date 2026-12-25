#ifndef SYLE_KRNL_PAGE_HPP
#define SYLE_KRNL_PAGE_HPP

#include <cstddef>
#include <cstdint>

#include "ptr.hpp"
#include "mem.hpp"
#include "../syle/boot.h"

namespace krnl::page {

    enum class cache : uint8_t { wb, uc, wc };
    enum class perm : uint8_t { ro, rw, rx, rwx };
    struct phys_range final { uint64_t base{}; size_t bytes{}; };
    struct mapping final {
            krnl::ptr<std::byte> virtual_base{};
            phys_range physical{};
            perm permissions{perm::rw};
            cache caching{cache::uc};
            explicit operator bool() const noexcept { return static_cast<bool>(virtual_base); }
    };

    struct svc final {
            [[nodiscard]] bool init(const syle_boot_info &boot) const noexcept;
            [[nodiscard]] uint64_t root() const noexcept;
            [[nodiscard]] krnl::ptr<std::byte> view(krnl::mem::hpa hpa) const noexcept;
            // MMIO supports UC and WC only. Other modes return an empty mapping.
            [[nodiscard]] mapping map_mmio(phys_range, cache) const noexcept;
            [[nodiscard]] krnl::ptr<std::byte> mmio(uint64_t hpa, size_t size) const noexcept;
            [[nodiscard]] krnl::ptr<std::byte> mmio_wc(uint64_t hpa, size_t size) const noexcept;
            [[nodiscard]] krnl::ptr<std::byte> framebuffer() const noexcept;
            [[nodiscard]] bool is_wb(krnl::mem::hpa hpa) const noexcept;
            [[nodiscard]] bool seal_code(krnl::mem::hpa hpa) const noexcept;
            [[nodiscard]] bool prepare_smp(krnl::mem::hpa trampoline_hpa, krnl::mem::hpa lapic_hpa) const noexcept;
            void note_ap_start() const noexcept;
            [[nodiscard]] bool ap_start_attempted() const noexcept;
    };

    [[nodiscard]] svc &ref() noexcept;

}  // namespace krnl::page

#endif /* SYLE_KRNL_PAGE_HPP */
