#pragma once
#include <stdint.h>

namespace syle::vmx {

    // Shared exactly between the private VMX lifetime/translation owners.
    struct spin_lock {
            uint8_t locked{};

            void lock() noexcept {
                while (__atomic_exchange_n(&locked, static_cast<uint8_t>(1u), __ATOMIC_ACQUIRE) != 0u) {
#if defined(__x86_64__) || defined(__i386__)
                    __builtin_ia32_pause();
#endif
                }
            }

            void unlock() noexcept {
                __atomic_store_n(&locked, static_cast<uint8_t>(0u), __ATOMIC_RELEASE);
            }
    };

    struct spin_guard {
            spin_lock &lk;

            explicit spin_guard(spin_lock &in_lk) noexcept : lk(in_lk) { lk.lock(); }
            ~spin_guard() noexcept { lk.unlock(); }
            spin_guard(const spin_guard &) = delete;
            spin_guard &operator=(const spin_guard &) = delete;
    };

}  // namespace syle::vmx
