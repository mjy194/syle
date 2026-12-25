#ifndef SYLE_KRNL_MEM_HPP
#define SYLE_KRNL_MEM_HPP

#include <cstdint>

#include "ptr.hpp"
#include "../syle/boot.h"

namespace krnl::mem {

    struct hpa final {
            uint64_t value{};
            hpa() = default;
            hpa(uint64_t raw) : value(raw) {}
            explicit operator bool() const noexcept { return value != 0u; }
    };

    // Allocate only complete pages in [min, max). Zero max uses the direct-map limit.
    struct zone final {
            uint64_t min{};
            uint64_t max{};
    };

    struct page final {
            hpa physical{};
            krnl::ptr<std::byte> view{};
            explicit operator bool() const noexcept { return static_cast<bool>(physical) && static_cast<bool>(view); }
            operator uint64_t() const noexcept { return physical.value; }
    };

    struct stats final {
            uint64_t limit{};
            uint64_t usable{};
            uint64_t free{};
            uint64_t allocated{};
    };

    /* Kernel-owned physical-memory service. This is the public C++ contract;
     * PMM/paging C symbols are implementation details of the kernel. */
    struct svc final {
            [[nodiscard]] bool init(const syle_boot_info &boot) const noexcept;
            [[nodiscard]] page alloc() const noexcept;
            [[nodiscard]] page alloc(zone range) const noexcept;
            [[nodiscard]] bool release(page &) const noexcept;
            [[nodiscard]] bool release(uint64_t raw) const noexcept;
            [[nodiscard]] krnl::ptr<std::byte> view(hpa) const noexcept;
            [[nodiscard]] stats get_stats() const noexcept;
            [[nodiscard]] uint64_t limit() const noexcept { return get_stats().limit; }
            [[nodiscard]] uint64_t allocated() const noexcept { return get_stats().allocated; }
    };

    [[nodiscard]] svc &ref() noexcept;

}  // namespace krnl::mem

#endif /* SYLE_KRNL_MEM_HPP */
