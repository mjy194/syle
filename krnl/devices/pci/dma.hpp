#pragma once

#include <cstddef>
#include <hv/hv_types.hpp>

namespace krnl::pci {
    // A live record keeps the upstream RAM grant in use, including after an
    // unmap accepted by the driver but not yet confirmed by its IOTLB.
    class dma_mappings final {
        public:
            static constexpr size_t capacity = 16;
            constexpr dma_mappings() noexcept = default;
            ~dma_mappings() noexcept { if (bound()) __builtin_trap(); }
            dma_mappings(const dma_mappings &) = delete;
            dma_mappings &operator=(const dma_mappings &) = delete;
            [[nodiscard]] syle::hv_status bind(const syle::iommu_ops &, uint64_t gpa, uint64_t hpa,
                                               uint64_t size, unsigned perms) noexcept;
            [[nodiscard]] syle::hv_status unbind(uint64_t gpa, uint64_t size) noexcept;
            [[nodiscard]] bool drain() noexcept;
            [[nodiscard]] size_t count() const noexcept { return _count; }
            [[nodiscard]] size_t mapped_count() const noexcept;
            [[nodiscard]] bool bound() const noexcept { return _count != 0; }
            [[nodiscard]] bool quarantined() const noexcept;
        private:
            friend class function;
            void open(uint16_t bdf) noexcept { _bdf = bdf; _open = true; }
            void close() noexcept { _open = false; }
            enum class state : uint8_t { mapped, unmap_pending, flush_pending };
            struct mapping {
                uint64_t gpa{}, hpa{}, size{};
                state phase{};
            };
            [[nodiscard]] bool revoke(size_t index) noexcept;
            mapping _ranges[capacity]{};
            syle::iommu_ops _ops{};
            size_t _count{};
            uint16_t _bdf{};
            bool _open{}, _busy{};
    };
}  // namespace krnl::pci
