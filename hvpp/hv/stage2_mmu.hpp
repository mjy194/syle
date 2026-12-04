#ifndef SYLE_HV_STAGE2_MMU_HPP
#define SYLE_HV_STAGE2_MMU_HPP

#include <cstdint>

namespace syle {

    enum class stage2_status : uint8_t {
        ok = 0,
        invalid,
        conflict,
        missing,
        out_of_memory,
        failed
    };

    struct stage2_mapping {
            uint64_t hpa{};
            unsigned page_shift{};
            unsigned permissions{};
            unsigned memory_type{};
    };

    /* Static function-table abstraction over two-dimensional guest-physical MMUs
     * (Intel EPT under hv/vmx/ or AMD NPT under hv/svm/). Zero RTTI / virtual tables. */
    struct stage2_mmu_ops {
            stage2_status (*map)(void *impl, uint64_t gpa, uint64_t hpa, uint64_t size, unsigned perms,
                                 unsigned mem_type, bool large) noexcept {};
            stage2_status (*unmap)(void *impl, uint64_t gpa, uint64_t size) noexcept {};
            stage2_status (*protect)(void *impl, uint64_t gpa, uint64_t size, unsigned perms) noexcept {};
            stage2_status (*retype)(void *impl, uint64_t gpa, uint64_t size, unsigned mem_type) noexcept {};
            stage2_status (*translate)(const void *impl, uint64_t gpa, stage2_mapping &out) noexcept {};
            bool (*can_edit)(void *impl) noexcept {};
            bool (*synchronize)(void *impl) noexcept {};
            bool (*publish)(void *impl) noexcept {};
            bool (*close)(void *impl) noexcept {};
            bool (*ready)(const void *impl) noexcept {};
            bool (*failed)(const void *impl) noexcept {};
            bool (*closed)(const void *impl) noexcept {};
            uint64_t (*root_pointer)(const void *impl) noexcept {};
    };

    /* Non-owning vendor-neutral view over a concrete Stage-2 MMU instance. */
    class stage2_mmu final {
        public:
            stage2_mmu() noexcept = default;
            stage2_mmu(void *impl, const stage2_mmu_ops *ops) noexcept : _impl(impl), _ops(ops) {}

            [[nodiscard]] bool bound() const noexcept {
                return _impl && _ops;
            }

            [[nodiscard]] stage2_status map(uint64_t gpa, uint64_t hpa, uint64_t size, unsigned perms,
                                            unsigned mem_type, bool large = true) noexcept {
                return _impl && _ops && _ops->map ? _ops->map(_impl, gpa, hpa, size, perms, mem_type, large)
                                                  : stage2_status::invalid;
            }

            [[nodiscard]] stage2_status unmap(uint64_t gpa, uint64_t size) noexcept {
                return _impl && _ops && _ops->unmap ? _ops->unmap(_impl, gpa, size) : stage2_status::invalid;
            }

            [[nodiscard]] stage2_status protect(uint64_t gpa, uint64_t size, unsigned perms) noexcept {
                return _impl && _ops && _ops->protect ? _ops->protect(_impl, gpa, size, perms) : stage2_status::invalid;
            }

            [[nodiscard]] stage2_status retype(uint64_t gpa, uint64_t size, unsigned mem_type) noexcept {
                return _impl && _ops && _ops->retype ? _ops->retype(_impl, gpa, size, mem_type) : stage2_status::invalid;
            }

            [[nodiscard]] stage2_status translate(uint64_t gpa, stage2_mapping &out) const noexcept {
                return _impl && _ops && _ops->translate ? _ops->translate(_impl, gpa, out) : stage2_status::invalid;
            }

            [[nodiscard]] bool can_edit() noexcept {
                return _impl && _ops && _ops->can_edit && _ops->can_edit(_impl);
            }

            [[nodiscard]] bool synchronize() noexcept {
                return _impl && _ops && _ops->synchronize && _ops->synchronize(_impl);
            }

            [[nodiscard]] bool publish() noexcept {
                return _impl && _ops && _ops->publish && _ops->publish(_impl);
            }

            [[nodiscard]] bool close() noexcept {
                return _impl && _ops && _ops->close && _ops->close(_impl);
            }

            [[nodiscard]] bool ready() const noexcept {
                return _impl && _ops && _ops->ready && _ops->ready(_impl);
            }

            [[nodiscard]] bool failed() const noexcept {
                return !_impl || !_ops || !_ops->failed || _ops->failed(_impl);
            }

            [[nodiscard]] bool closed() const noexcept {
                return !_impl || !_ops || (_ops->closed && _ops->closed(_impl));
            }

            [[nodiscard]] uint64_t root_pointer() const noexcept {
                return _impl && _ops && _ops->root_pointer ? _ops->root_pointer(_impl) : 0;
            }

        private:
            void *_impl{};
            const stage2_mmu_ops *_ops{};
    };

}  // namespace syle
#endif /* SYLE_HV_STAGE2_MMU_HPP */
