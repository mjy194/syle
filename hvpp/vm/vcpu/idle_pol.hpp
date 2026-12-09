#ifndef SYLE_VM_VCPU_IDLE_POL_HPP
#define SYLE_VM_VCPU_IDLE_POL_HPP

#include <stdint.h>

#include "exc_unit.hpp"

namespace syle {

    enum class idle_rc : uint8_t {
        committed = 0,
        rejected = 1,
        fatal = 2,
    };

    class idle_pol final {
        public:
            static constexpr uint64_t kRflagsMask = UINT64_C(0x250ed7);
            static constexpr uint64_t kRflagsFixed1 = UINT64_C(0x2);
            static constexpr uint64_t kRflagsTf = UINT64_C(0x100);
            static constexpr uint64_t kRflagsIf = UINT64_C(0x200);
            static constexpr uint64_t kRflagsRf = UINT64_C(0x10000);

            constexpr idle_pol() noexcept = default;
            idle_pol(const idle_pol &) = delete;
            idle_pol &operator=(const idle_pol &) = delete;

            inline void reset() noexcept {
                _resume_rip = 0;
                _halt_flags = 0;
                _halts = 0;
                _wakeups = 0;
                _idle_exits = 0;
                _pauses = 0;
                _halted = false;
                _busy = false;
                _failed = false;
            }

            [[nodiscard]] static constexpr bool canonical(uint64_t a) noexcept {
                return (a >> 47) == 0 || (a >> 47) == 0x1ffffu;
            }

            [[nodiscard]] static constexpr bool flags_ok(uint64_t f) noexcept {
                return (f & kRflagsFixed1) != 0 && (f & ~kRflagsMask) == 0 && (f & kRflagsTf) == 0;
            }

            [[nodiscard]] static constexpr bool pause_flags_ok(uint64_t f) noexcept {
                return (f & kRflagsFixed1) != 0 && (f & ~kRflagsMask) == 0;
            }

            [[nodiscard]] static constexpr bool receipt_reason(uint64_t reason, bool allow_mtf = false) noexcept {
                if (allow_mtf && reason == 37u)
                    return true;
                switch (reason) {
                    case 1u:
                    case 10u:
                    case 12u:
                    case 14u:
                    case 15u:
                    case 16u:
                    case 28u:
                    case 29u:
                    case 30u:
                    case 31u:
                    case 32u:
                    case 40u:
                    case 48u:
                    case 52u:
                    case 54u:
                    case 55u:
                        return true;
                    default:
                        return false;
                }
            }

            [[nodiscard]] idle_rc enter_halt(uint64_t rip, uint64_t rflags, uint64_t blocking, hw_wr_fn wr,
                                             void *ctx) noexcept;

            [[nodiscard]] idle_rc after_halt(bool proven, bool injected, bool receipt, uint64_t reason, uint64_t rip,
                                             uint64_t rflags, uint64_t blocking, uint64_t activity,
                                             uint64_t pending_dbg, uint64_t dr7, uint64_t entry_info,
                                             uint64_t vectoring, uint64_t exit_intr, hw_wr_fn wr, void *ctx,
                                             bool allow_mtf = false) noexcept;

            [[nodiscard]] idle_rc retire_pause(uint64_t rflags, uint64_t blocking, uint64_t next_rip, hw_wr_fn wr,
                                               void *ctx) noexcept;

            [[nodiscard]] constexpr bool halted() const noexcept { return _halted; }
            [[nodiscard]] constexpr bool failed() const noexcept { return _failed; }
            [[nodiscard]] constexpr uint64_t resume_rip() const noexcept { return _resume_rip; }
            [[nodiscard]] constexpr uint64_t halt_flags() const noexcept { return _halt_flags; }
            [[nodiscard]] constexpr uint64_t halts() const noexcept { return _halts; }
            [[nodiscard]] constexpr uint64_t wakeups() const noexcept { return _wakeups; }
            [[nodiscard]] constexpr uint64_t idle_exits() const noexcept { return _idle_exits; }
            [[nodiscard]] constexpr uint64_t pauses() const noexcept { return _pauses; }

        private:
            idle_rc fail() noexcept {
                _failed = true;
                _busy = false;
                return idle_rc::fatal;
            }

            bool store(hw_wr_fn wr, void *ctx, uint32_t field, uint64_t val) noexcept;

            uint64_t _resume_rip{};
            uint64_t _halt_flags{};
            uint64_t _halts{};
            uint64_t _wakeups{};
            uint64_t _idle_exits{};
            uint64_t _pauses{};
            bool _halted{};
            bool _busy{};
            bool _failed{};
    };

}  // namespace syle

#endif /* SYLE_VM_VCPU_IDLE_POL_HPP */
