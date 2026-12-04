#ifndef SYLE_HV_PASSTHROUGH_HPP
#define SYLE_HV_PASSTHROUGH_HPP

#include <cstdint>

namespace syle {

    /* Optional DMA isolation hook for future Intel VT-d / AMD-Vi IOMMU backends. */
    struct iommu_ops {
            void *ctx{};
            bool (*map_dma)(void *ctx, uint16_t bdf, uint64_t gpa, uint64_t hpa, uint64_t size,
                            unsigned perms) noexcept {};
            bool (*unmap_dma)(void *ctx, uint16_t bdf, uint64_t gpa, uint64_t size) noexcept {};
            bool (*flush_iotlb)(void *ctx, uint16_t bdf) noexcept {};
    };

    struct passthrough_hw_ops {
            void *ctx{};
            bool (*bind_irq)(void *ctx, uint16_t bdf, uint32_t host_irq) noexcept {};
            bool (*unbind_irq)(void *ctx, uint16_t bdf, uint32_t host_irq) noexcept {};
            bool (*service_irq)(void *ctx, uint16_t bdf, uint32_t host_irq) noexcept {};
    };

    /* Fail-closed hardware ownership record for one passed-through PCI function.
     * Policy (which BDFs are permitted) belongs in vmm/boot; hv enforces ownership & teardown. */
    class passthrough_device final {
        public:
            passthrough_device() noexcept = default;

            ~passthrough_device() noexcept {
                if (_attached)
                    __builtin_trap();
            }

            passthrough_device(const passthrough_device &) = delete;
            passthrough_device &operator=(const passthrough_device &) = delete;

            [[nodiscard]] bool attach(uint16_t bdf, uint32_t host_irq, const passthrough_hw_ops &hw,
                                      const iommu_ops *iommu = nullptr) noexcept;
            [[nodiscard]] bool detach() noexcept;
            [[nodiscard]] bool service_irq() noexcept;
            [[nodiscard]] bool map_dma(uint64_t gpa, uint64_t hpa, uint64_t size, unsigned perms) noexcept;
            [[nodiscard]] bool unmap_dma(uint64_t gpa, uint64_t size) noexcept;

            [[nodiscard]] bool attached() const noexcept {
                return _attached;
            }

            [[nodiscard]] bool failed() const noexcept {
                return _failed;
            }

            [[nodiscard]] uint16_t bdf() const noexcept {
                return _bdf;
            }

        private:
            uint16_t _bdf{};
            uint32_t _host_irq{};
            passthrough_hw_ops _hw{};
            iommu_ops _iommu{};
            bool _has_iommu{};
            bool _attached{};
            bool _failed{};
    };

}  // namespace syle
#endif /* SYLE_HV_PASSTHROUGH_HPP */
