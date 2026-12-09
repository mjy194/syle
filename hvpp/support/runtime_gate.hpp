#ifndef SYLE_SUPPORT_RUNTIME_GATE_HPP
#define SYLE_SUPPORT_RUNTIME_GATE_HPP

#include <cstdint>

namespace syle::detail {
    // Management serializes open/reopen; close may race with runtime borrows.
    // Generation reads are atomic even before a borrower acquires admission.
    class runtime_gate final {
        public:
            bool open() noexcept {
                if (__atomic_load_n(&_state, __ATOMIC_ACQUIRE) != closed)
                    return false;
                const auto generation = __atomic_load_n(&_generation, __ATOMIC_RELAXED);
                if (generation == UINT64_MAX)
                    return false;
                __atomic_store_n(&_generation, generation + 1, __ATOMIC_RELEASE);
                __atomic_store_n(&_state, uint64_t{0}, __ATOMIC_RELEASE);
                return true;
            }

            bool close() noexcept {
                return (__atomic_fetch_or(&_state, closed, __ATOMIC_ACQ_REL) & ~closed) == 0;
            }

            bool accepting() const noexcept {
                return (__atomic_load_n(&_state, __ATOMIC_ACQUIRE) & closed) == 0;
            }

            bool closed_and_drained() const noexcept {
                return __atomic_load_n(&_state, __ATOMIC_ACQUIRE) == closed;
            }

            uint64_t generation() const noexcept {
                return __atomic_load_n(&_generation, __ATOMIC_ACQUIRE);
            }

            bool acquire(uint64_t generation) noexcept {
                uint64_t current = __atomic_load_n(&_state, __ATOMIC_ACQUIRE);
                for (;;) {
                    if ((current & closed) || current == closed - 1)
                        return false;
                    if (__atomic_compare_exchange_n(&_state, &current, current + 1, false, __ATOMIC_ACQUIRE,
                                                    __ATOMIC_RELAXED))
                        break;
                }
                if (generation == __atomic_load_n(&_generation, __ATOMIC_ACQUIRE))
                    return true;
                release();
                return false;
            }

            void release() noexcept {
                __atomic_fetch_sub(&_state, uint64_t{1}, __ATOMIC_RELEASE);
            }

        private:
            static constexpr uint64_t closed = uint64_t{1} << 63;
            uint64_t _state{closed};
            uint64_t _generation{};
    };

    class runtime_reference final {
        public:
            explicit runtime_reference(runtime_gate &gate) noexcept
                : _gate(gate), _held(gate.acquire(gate.generation())) {}

            runtime_reference(runtime_gate &gate, uint64_t generation) noexcept
                : _gate(gate), _held(gate.acquire(generation)) {}

            ~runtime_reference() noexcept {
                if (_held)
                    _gate.release();
            }

            explicit operator bool() const noexcept {
                return _held;
            }

            runtime_reference(const runtime_reference &) = delete;
            runtime_reference &operator=(const runtime_reference &) = delete;

        private:
            runtime_gate &_gate;
            bool _held;
    };
}  // namespace syle::detail
#endif
