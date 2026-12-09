#ifndef SYLE_VM_VCPU_EXC_UNIT_HPP
#define SYLE_VM_VCPU_EXC_UNIT_HPP

#include <stddef.h>
#include <stdint.h>

namespace syle {

    enum class exc_kind : uint8_t {
        none = 0,
        irq = 1,
        nmi = 2,
        gp = 3,
        pf = 4,
    };

    using hw_rd_fn = bool (*)(void *ctx, uint32_t field, uint64_t *out);
    using hw_wr_fn = bool (*)(void *ctx, uint32_t field, uint64_t value);

    class gp_guard final {
        public:
            static constexpr uint32_t max_entries = 8u;

            constexpr gp_guard() noexcept = default;

            inline void reset() noexcept {
                _count = 0;
                for (uint32_t i = 0; i < max_entries; ++i) {
                    _rip[i] = 0;
                    _cr3[i] = 0;
                }
            }

            [[nodiscard]] inline bool seen(uint64_t rip, uint64_t cr3) const noexcept {
                for (uint32_t i = 0; i < _count; ++i)
                    if (_rip[i] == rip && _cr3[i] == cr3)
                        return true;
                return false;
            }

            [[nodiscard]] inline bool record(uint64_t rip, uint64_t cr3) noexcept {
                if (_count >= max_entries || seen(rip, cr3))
                    return false;
                _rip[_count] = rip;
                _cr3[_count] = cr3;
                ++_count;
                return true;
            }

            [[nodiscard]] constexpr uint32_t count() const noexcept { return _count; }

        private:
            uint64_t _rip[max_entries]{};
            uint64_t _cr3[max_entries]{};
            uint32_t _count{};
    };

    class exc_unit final {
        public:
            static constexpr uint32_t kIntrInfoNmi = UINT32_C(0x80000202);
            static constexpr uint32_t kIntrInfoGp = UINT32_C(0x80000b0d);
            static constexpr uint32_t kIntrInfoPf = UINT32_C(0x80000b0e);
            static constexpr uint64_t kRflagsRf = UINT64_C(0x10000);

            constexpr exc_unit() noexcept = default;
            exc_unit(const exc_unit &) = delete;
            exc_unit &operator=(const exc_unit &) = delete;

            inline void reset() noexcept {
                _kind = exc_kind::none;
                _vector = 0;
                _error_code = 0;
                _busy = false;
                _failed = false;
            }

            [[nodiscard]] static constexpr bool irq_vector_valid(uint8_t vec) noexcept { return vec >= 0x10u; }

            [[nodiscard]] static constexpr bool gp_exit_reason_ok(uint32_t reason) noexcept {
                switch (reason) {
                    case 10u:
                    case 14u:
                    case 15u:
                    case 16u:
                    case 28u:
                    case 29u:
                    case 30u:
                    case 31u:
                    case 32u:
                    case 40u:
                    case 55u:
                        return true;
                    default:
                        return false;
                }
            }

            [[nodiscard]] bool stage_irq(uint8_t vec, hw_wr_fn wr, void *ctx) noexcept;
            [[nodiscard]] bool stage_nmi(hw_wr_fn wr, void *ctx) noexcept;
            [[nodiscard]] bool stage_gp(uint64_t rflags, hw_wr_fn wr, void *ctx) noexcept;
            [[nodiscard]] bool stage_pf(uint64_t rflags, uint32_t error_code, hw_wr_fn wr, void *ctx) noexcept;

            [[nodiscard]] bool verify_entry(hw_rd_fn rd, void *ctx) noexcept;
            [[nodiscard]] bool complete(bool proven, uint32_t reason, uint32_t vectoring, uint32_t interruption,
                                        hw_wr_fn wr, void *ctx) noexcept;

            [[nodiscard]] constexpr bool pending() const noexcept { return _kind != exc_kind::none; }
            [[nodiscard]] constexpr bool failed() const noexcept { return _failed; }
            [[nodiscard]] constexpr exc_kind kind() const noexcept { return _kind; }
            [[nodiscard]] constexpr uint8_t vector() const noexcept { return _vector; }
            [[nodiscard]] constexpr uint32_t error_code() const noexcept { return _error_code; }

        private:
            bool write_fields(hw_wr_fn wr, void *ctx, const uint32_t *fields, const uint64_t *values,
                              size_t count) noexcept;
            bool match_fields(hw_rd_fn rd, void *ctx, const uint32_t *fields, const uint64_t *values,
                              size_t count) noexcept;

            uint32_t _error_code{};
            exc_kind _kind{exc_kind::none};
            uint8_t _vector{};
            bool _busy{};
            bool _failed{};
    };

}  // namespace syle

#endif /* SYLE_VM_VCPU_EXC_UNIT_HPP */
