#ifndef SYLE_VM_IRQ_VTIMER_HPP
#define SYLE_VM_IRQ_VTIMER_HPP

#include <cstdint>

namespace syle {

    /* Freestanding C++20 virtual timer engine (monotonic nanosecond domain).
     * Fail-closed on backwards time or arithmetic overflow; coalesces periodic expiries
     * using pure 64-bit integer math (no __udivti3). */
    class vtimer final {
        public:
            vtimer() noexcept = default;
            vtimer(const vtimer &) = delete;
            vtimer &operator=(const vtimer &) = delete;
            vtimer(vtimer &&) = delete;
            vtimer &operator=(vtimer &&) = delete;

            inline void reset(uint64_t now_ns = 0) noexcept {
                _last_now_ns = now_ns;
                _deadline_ns = 0;
                _period_ns = 0;
                _expirations = 0;
                _vector = 0;
                _armed = false;
                _periodic = false;
                _masked = true;
                _failed = false;
            }

            void arm_once(uint64_t dl_ns) noexcept;
            void arm_period(uint64_t per_ns) noexcept;
            void disarm() noexcept;
            [[nodiscard]] bool poll(uint64_t now_ns, uint8_t &vec) noexcept;

            /* Shared overflow-safe periodic phase advancement for nanosecond and bus-tick timers. */
            [[nodiscard]] static constexpr bool advance_periodic(uint64_t elapsed, uint64_t &deadline,
                                                                 uint64_t period, uint64_t &expirations) noexcept {
                if (!period)
                    return false;
                if (elapsed < deadline)
                    return true;
                const uint64_t k = (elapsed - deadline) / period + 1u;
                if (k > (UINT64_MAX - deadline) / period || k > UINT64_MAX - expirations)
                    return false;
                deadline += k * period;
                expirations += k;
                return true;
            }

            void set_vec(uint8_t vec) noexcept { _vector = vec; }
            void set_masked(bool masked) noexcept { _masked = masked; }
            void set_now(uint64_t now_ns) noexcept;

            [[nodiscard]] bool armed() const noexcept { return _armed; }
            [[nodiscard]] bool periodic() const noexcept { return _periodic; }
            [[nodiscard]] bool masked() const noexcept { return _masked; }
            [[nodiscard]] bool failed() const noexcept { return _failed; }
            [[nodiscard]] uint8_t vector() const noexcept { return _vector; }
            [[nodiscard]] uint64_t last_now_ns() const noexcept { return _last_now_ns; }
            [[nodiscard]] uint64_t deadline_ns() const noexcept { return _deadline_ns; }
            [[nodiscard]] uint64_t period_ns() const noexcept { return _period_ns; }
            [[nodiscard]] uint64_t expirations() const noexcept { return _expirations; }
            [[nodiscard]] uint64_t remaining_ns(uint64_t now_ns) const noexcept;

        private:
            uint64_t _last_now_ns{};
            uint64_t _deadline_ns{};
            uint64_t _period_ns{};
            uint64_t _expirations{};
            uint8_t _vector{};
            bool _armed{};
            bool _periodic{};
            bool _masked{true};
            bool _failed{};
    };

}  // namespace syle

#endif /* SYLE_VM_IRQ_VTIMER_HPP */
