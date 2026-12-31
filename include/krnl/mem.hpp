#ifndef SYLE_KRNL_MEM_HPP
#define SYLE_KRNL_MEM_HPP

#include <cstddef>
#include <cstdint>

#include "ptr.hpp"

struct syle_boot_info;

namespace krnl::mem {

    inline constexpr uint64_t kPageSize = UINT64_C(4096);
    inline constexpr uint64_t kLowDirectLimit = UINT64_C(0x100000000);
    inline constexpr uint64_t kHighDirectBase = UINT64_C(0xffff800000000000);
    inline constexpr uint64_t kDirectMapLimit = UINT64_C(1) << 47;
    inline constexpr unsigned kMaxRanges = 4096u;
    inline constexpr unsigned kMaxDescriptors = 1024u;

    [[nodiscard]] constexpr uintptr_t direct_map_va(uint64_t pa, uint64_t limit) noexcept {
        if (pa >= limit)
            return 0u;
        return static_cast<uintptr_t>(pa < kLowDirectLimit ? pa : kHighDirectBase + pa);
    }

    struct hpa final {
        uint64_t val{};
        constexpr hpa() noexcept = default;
        constexpr hpa(uint64_t raw) noexcept : val(raw) {}
        [[nodiscard]] constexpr explicit operator bool() const noexcept { return val != 0u; }
        [[nodiscard]] constexpr operator uint64_t() const noexcept { return val; }
    };

    struct page final {
        hpa pa{};
        krnl::ptr<std::byte> va{};
        [[nodiscard]] constexpr explicit operator bool() const noexcept {
            return static_cast<bool>(pa) && static_cast<bool>(va);
        }
        [[nodiscard]] constexpr operator uint64_t() const noexcept { return pa.val; }
    };

    struct stats final {
        uint64_t limit{};
        uint64_t usable{};
        uint64_t free{};
        uint64_t used{};
    };

    // Physical page allocation & out-of-order reclamation/reuse (no zone exposed).
    [[nodiscard]] bool init(const syle_boot_info *boot) noexcept;
    [[nodiscard]] page alloc() noexcept;
    [[nodiscard]] page alloc_below(uint64_t limit) noexcept;
    [[nodiscard]] page alloc_above(uint64_t min) noexcept;
    [[nodiscard]] page alloc_between(uint64_t min, uint64_t limit) noexcept;
    [[nodiscard]] page alloc_zero() noexcept;
    [[nodiscard]] bool free(page &p) noexcept;
    [[nodiscard]] bool free(hpa pa) noexcept;
    [[nodiscard]] krnl::ptr<std::byte> view(hpa pa) noexcept;
    [[nodiscard]] stats info() noexcept;
    [[nodiscard]] uint64_t limit() noexcept;
    [[nodiscard]] uint64_t used() noexcept;

    // Kernel page-table capabilities.
    namespace pgt {
        enum class cache : uint8_t { uc, wc };

        void init(const syle_boot_info *boot) noexcept;
        [[nodiscard]] uint64_t root() noexcept;
        [[nodiscard]] bool is_wb(hpa pa) noexcept;
        [[nodiscard]] krnl::ptr<std::byte> mmio(uint64_t pa, size_t len, cache mode = cache::uc) noexcept;
        [[nodiscard]] krnl::ptr<std::byte> mmio_wc(uint64_t pa, size_t len) noexcept;
        [[nodiscard]] krnl::ptr<std::byte> fb() noexcept;
        [[nodiscard]] bool seal_code(hpa pa) noexcept;
        [[nodiscard]] bool prepare_smp(uint64_t trampoline, uint64_t lapic) noexcept;
        void note_ap_start() noexcept;
        [[nodiscard]] bool ap_start_attempted() noexcept;
    }  // namespace pgt

    // IOMMU / DMA domain handle (PCI device enumeration stays in dev::pci).
    namespace dma {
        struct bdf final {
            uint8_t bus{};
            uint8_t dev{};
            uint8_t fn{};

            [[nodiscard]] constexpr uint16_t packed() const noexcept {
                return static_cast<uint16_t>((static_cast<uint16_t>(bus) << 8u) |
                                             (static_cast<uint16_t>(dev & 0x1fu) << 3u) |
                                             static_cast<uint16_t>(fn & 0x7u));
            }
        };

        struct range final {
            uint64_t iova{};
            const uint64_t *pages{};
            size_t cnt{};
            bool (*page_at)(const void *ctx, size_t idx, uint64_t &out_hpa) noexcept {};
            const void *ctx{};

            [[nodiscard]] bool resolve(size_t idx, uint64_t &out_hpa) const noexcept {
                if (idx >= cnt)
                    return false;
                if (page_at)
                    return page_at(ctx, idx, out_hpa);
                if (!pages)
                    return false;
                out_hpa = pages[idx];
                return true;
            }
        };

        [[nodiscard]] bool authorize(bdf dev) noexcept;
        [[nodiscard]] bool revoke(bdf dev) noexcept;
        [[nodiscard]] bool supported(bdf dev) noexcept;
        [[nodiscard]] bool active() noexcept;
        [[nodiscard]] bool enable(const bdf *devs, uint32_t dev_cnt,
                                  const range *ranges, size_t range_cnt) noexcept;
        [[nodiscard]] bool disable() noexcept;
        [[nodiscard]] bool flush(uint16_t packed_bdf = 0xffffu) noexcept;
        void log_status() noexcept;

        // Owning IOMMU domain handle (fail-closed: explicit close() required).
        class dom final {
            public:
                constexpr dom() noexcept = default;
                ~dom() noexcept {
                    if (_open)
                        __builtin_trap();
                }
                dom(const dom &) = delete;
                dom &operator=(const dom &) = delete;

                [[nodiscard]] bool open(const bdf *devs, uint32_t dev_cnt,
                                        const range *ranges, size_t range_cnt) noexcept;
                [[nodiscard]] bool flush(uint16_t packed_bdf = 0xffffu) noexcept;
                [[nodiscard]] bool close() noexcept;
                [[nodiscard]] bool is_open() const noexcept { return _open; }
                [[nodiscard]] uint16_t did() const noexcept;

            private:
                uint16_t _slot{UINT16_MAX};
                bool _open{};
        };
    }  // namespace dma

}  // namespace krnl::mem

#endif /* SYLE_KRNL_MEM_HPP */
