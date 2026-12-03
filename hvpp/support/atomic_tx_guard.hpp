#ifndef SYLE_SUPPORT_ATOMIC_TX_GUARD_HPP
#define SYLE_SUPPORT_ATOMIC_TX_GUARD_HPP

#include <cstdint>

namespace syle::detail {

    /* Shared VM-level transaction state: distinguishes same-CPU reentry (fatal)
     * from cross-CPU SMP contention (serialized via atomic owner_cpu spin). */
    struct atomic_tx_state {
            static constexpr uint32_t unlocked = UINT32_MAX;

            uint32_t owner_cpu{unlocked};
            uint8_t failed{0};

            [[nodiscard]] bool is_failed() const noexcept {
                return __atomic_load_n(&failed, __ATOMIC_ACQUIRE) != 0;
            }

            void latch_failed() noexcept {
                __atomic_store_n(&failed, uint8_t{1}, __ATOMIC_RELEASE);
            }

            [[nodiscard]] bool is_busy() const noexcept {
                return __atomic_load_n(&owner_cpu, __ATOMIC_ACQUIRE) != unlocked;
            }

            void reset() noexcept {
                __atomic_store_n(&owner_cpu, unlocked, __ATOMIC_RELEASE);
                __atomic_store_n(&failed, uint8_t{0}, __ATOMIC_RELEASE);
            }
    };

    class atomic_tx_guard final {
        public:
            explicit atomic_tx_guard(atomic_tx_state &state, uint32_t cpu_id = 0) noexcept : _state(state) {
                if (cpu_id == atomic_tx_state::unlocked || _state.is_failed()) {
                    _state.latch_failed();
                    return;
                }
                for (;;) {
                    uint32_t expected = atomic_tx_state::unlocked;
                    if (__atomic_compare_exchange_n(&_state.owner_cpu, &expected, cpu_id, true, __ATOMIC_ACQUIRE,
                                                    __ATOMIC_ACQUIRE)) {
                        if (_state.is_failed()) {
                            __atomic_store_n(&_state.owner_cpu, atomic_tx_state::unlocked, __ATOMIC_RELEASE);
                            return;
                        }
                        _holds_lock = true;
                        _admitted = true;
                        return;
                    }
                    if (expected == cpu_id) {
                        /* Same-CPU reentry: latch sticky failure without stealing outer lock. */
                        _state.latch_failed();
                        return;
                    }
                    if (_state.is_failed())
                        return;
#if defined(__x86_64__) || defined(__i386__)
                        __builtin_ia32_pause();
#else
                        __asm__ volatile("" ::: "memory");
#endif

                }
            }

            ~atomic_tx_guard() noexcept {
                if (_holds_lock) {
                    if (!_committed)
                        _state.latch_failed();
                    __atomic_store_n(&_state.owner_cpu, atomic_tx_state::unlocked, __ATOMIC_RELEASE);
                }
            }

            atomic_tx_guard(const atomic_tx_guard &) = delete;
            atomic_tx_guard &operator=(const atomic_tx_guard &) = delete;

            [[nodiscard]] bool admitted() const noexcept {
                return _admitted;
            }

            void commit() noexcept {
                _committed = true;
            }

        private:
            atomic_tx_state &_state;
            bool _holds_lock{};
            bool _admitted{};
            bool _committed{};
    };

}  // namespace syle::detail
#endif /* SYLE_SUPPORT_ATOMIC_TX_GUARD_HPP */
