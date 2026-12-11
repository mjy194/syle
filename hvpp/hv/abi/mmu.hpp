#ifndef SYLE_HV_MMU_HPP
#define SYLE_HV_MMU_HPP

#include <cstdint>

namespace syle::abi {

    enum class hv_mmu_rc : uint8_t {
        ok = 0,
        inval,
        conflict,
        miss,
        oom,
        fail
    };

    /* Host physical memory extent: contiguous range when pages == nullptr,
     * otherwise a 4 KiB-indexed array of host physical page addresses. */
    struct hv_phys_ext {
            uint64_t hpa{};
            uint64_t size{};
            const uint64_t *pages{};
    };

    struct hv_mmu_map {
            uint64_t hpa{};
            uint8_t shift{};
            uint8_t perm{};
            uint8_t mtype{};
    };

    /* Static function-table abstraction over x86-64 hardware guest-physical MMUs
     * (Intel EPT under hv/vmx/ or AMD NPT under hv/svm/). Zero RTTI / virtual tables. */
    struct hv_mmu_ops {
            hv_mmu_rc (*map)(void *ctx, uint64_t gpa, uint64_t hpa, uint64_t sz, uint8_t perm, uint8_t mtype,
                             bool large) noexcept {};
            hv_mmu_rc (*unmap)(void *ctx, uint64_t gpa, uint64_t sz) noexcept {};
            hv_mmu_rc (*prot)(void *ctx, uint64_t gpa, uint64_t sz, uint8_t perm) noexcept {};
            hv_mmu_rc (*retype)(void *ctx, uint64_t gpa, uint64_t sz, uint8_t mtype) noexcept {};
            hv_mmu_rc (*xlate)(const void *ctx, uint64_t gpa, hv_mmu_map &out) noexcept {};
            bool (*can_edit)(void *ctx) noexcept {};
            bool (*sync)(void *ctx) noexcept {};
            bool (*pub)(void *ctx) noexcept {};
            bool (*try_close)(void *ctx) noexcept {};
            bool (*ready)(const void *ctx) noexcept {};
            bool (*failed)(const void *ctx) noexcept {};
            bool (*closed)(const void *ctx) noexcept {};
            uint64_t (*root_pa)(const void *ctx) noexcept {};
    };

    /* Vendor-neutral hardware MMU handle (aliased as syle::hv::mmu).
     * Optional generation-checked validity predicate allows an owner to revoke
     * all previously issued copies of a borrowed view in O(1) without heap/RTTI. */
    class hv_mmu final {
        public:
            using validity_fn = bool (*)(const void *ctx, uint64_t token) noexcept;

            hv_mmu() noexcept = default;
            hv_mmu(void *ctx, const hv_mmu_ops *ops) noexcept : _ctx(ctx), _ops(ops) {}
            hv_mmu(void *ctx, const hv_mmu_ops *ops, validity_fn valid, uint64_t token) noexcept
                : _ctx(ctx), _ops(ops), _valid(valid), _token(token) {}

            [[nodiscard]] bool bound() const noexcept {
                return _ctx && _ops && (!_valid || _valid(_ctx, _token));
            }

            [[nodiscard]] hv_mmu_rc map(uint64_t gpa, uint64_t hpa, uint64_t sz, uint8_t perm, uint8_t mtype,
                                        bool large = true) noexcept {
                return bound() && _ops->map ? _ops->map(_ctx, gpa, hpa, sz, perm, mtype, large) : hv_mmu_rc::inval;
            }

            [[nodiscard]] hv_mmu_rc unmap(uint64_t gpa, uint64_t sz) noexcept {
                return bound() && _ops->unmap ? _ops->unmap(_ctx, gpa, sz) : hv_mmu_rc::inval;
            }

            [[nodiscard]] hv_mmu_rc prot(uint64_t gpa, uint64_t sz, uint8_t perm) noexcept {
                return bound() && _ops->prot ? _ops->prot(_ctx, gpa, sz, perm) : hv_mmu_rc::inval;
            }

            [[nodiscard]] hv_mmu_rc retype(uint64_t gpa, uint64_t sz, uint8_t mtype) noexcept {
                return bound() && _ops->retype ? _ops->retype(_ctx, gpa, sz, mtype) : hv_mmu_rc::inval;
            }

            [[nodiscard]] hv_mmu_rc xlate(uint64_t gpa, hv_mmu_map &out) const noexcept {
                return bound() && _ops->xlate ? _ops->xlate(_ctx, gpa, out) : hv_mmu_rc::inval;
            }

            [[nodiscard]] bool can_edit() noexcept {
                return bound() && _ops->can_edit && _ops->can_edit(_ctx);
            }

            [[nodiscard]] bool sync() noexcept {
                return bound() && _ops->sync && _ops->sync(_ctx);
            }

            [[nodiscard]] bool pub() noexcept {
                return bound() && _ops->pub && _ops->pub(_ctx);
            }

            [[nodiscard]] bool try_close() noexcept {
                return bound() && _ops->try_close && _ops->try_close(_ctx);
            }

            [[nodiscard]] bool ready() const noexcept {
                return bound() && _ops->ready && _ops->ready(_ctx);
            }

            [[nodiscard]] bool failed() const noexcept {
                return !bound() || !_ops->failed || _ops->failed(_ctx);
            }

            [[nodiscard]] bool closed() const noexcept {
                return !bound() || (_ops->closed && _ops->closed(_ctx));
            }

            [[nodiscard]] uint64_t root_pa() const noexcept {
                return bound() && _ops->root_pa ? _ops->root_pa(_ctx) : 0;
            }

        private:
            void *_ctx{};
            const hv_mmu_ops *_ops{};
            validity_fn _valid{};
            uint64_t _token{};
    };

}  // namespace syle::abi
#endif /* SYLE_HV_MMU_HPP */
