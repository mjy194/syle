#pragma once

#include <cstdint>

namespace syle::detail {

    /* VM topology writers are already serialized by the management owner.
     * Count their synchronous scopes (including nested callbacks) to make
     * an exclusive aperture borrow nonblocking and mutually exclusive
     * with any supported topology change. This is not a scheduler lock. */
    class aperture_gate final {
        public:
            [[nodiscard]] bool borrowed() const noexcept {
                return __atomic_load_n(&_state, __ATOMIC_ACQUIRE) == borrowed_flag;
            }

        private:
            friend class aperture_edit;
            friend class aperture_borrow;
            static constexpr uint32_t borrowed_flag = UINT32_C(1) << 31;

            [[nodiscard]] bool enter_edit() noexcept {
                uint32_t count = __atomic_load_n(&_state, __ATOMIC_RELAXED);
                while (count < borrowed_flag - 1u) {
                    if (__atomic_compare_exchange_n(&_state, &count, count + 1u, false,
                                                   __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
                        return true;
                }
                return false;
            }

            void leave_edit() noexcept {
                __atomic_fetch_sub(&_state, 1u, __ATOMIC_ACQ_REL);
            }

            [[nodiscard]] bool borrow() noexcept {
                uint32_t expected = 0u;
                return __atomic_compare_exchange_n(&_state, &expected, borrowed_flag, false,
                                                   __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
            }

            void release() noexcept {
                __atomic_store_n(&_state, 0u, __ATOMIC_RELEASE);
            }

            uint32_t _state{};
    };

    class aperture_edit final {
        public:
            explicit aperture_edit(aperture_gate *gate) noexcept : _gate(gate), _held(!gate || gate->enter_edit()) {}
            ~aperture_edit() noexcept {
                if (_gate && _held)
                    _gate->leave_edit();
            }
            aperture_edit(const aperture_edit &) = delete;
            aperture_edit &operator=(const aperture_edit &) = delete;
            [[nodiscard]] explicit operator bool() const noexcept { return _held; }
            [[nodiscard]] bool holds(const aperture_gate *gate) const noexcept { return _held && _gate == gate; }

        private:
            aperture_gate *_gate;
            bool _held;
    };

    class aperture_borrow final {
        public:
            explicit aperture_borrow(aperture_gate &gate) noexcept : aperture_borrow(&gate) {}
            explicit aperture_borrow(aperture_gate *gate) noexcept : _gate(gate), _held(!gate || gate->borrow()) {}
            ~aperture_borrow() noexcept {
                if (_gate && _held)
                    _gate->release();
            }
            aperture_borrow(const aperture_borrow &) = delete;
            aperture_borrow &operator=(const aperture_borrow &) = delete;
            [[nodiscard]] explicit operator bool() const noexcept { return _held; }

        private:
            aperture_gate *_gate;
            bool _held;
    };

} // namespace syle::detail
