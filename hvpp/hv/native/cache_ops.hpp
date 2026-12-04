#ifndef SYLE_HV_NATIVE_CACHE_OPS_HPP
#define SYLE_HV_NATIVE_CACHE_OPS_HPP

#include <cstdint>

namespace syle::hv_native {

    inline void lfence() noexcept {
#if defined(__x86_64__) || defined(__i386__)
        __asm__ volatile("lfence" ::: "memory");
#else
        __asm__ volatile("" ::: "memory");
#endif
    }

    inline void mfence() noexcept {
#if defined(__x86_64__) || defined(__i386__)
        __asm__ volatile("mfence" ::: "memory");
#else
        __asm__ volatile("" ::: "memory");
#endif
    }

    inline void pause() noexcept {
#if defined(__x86_64__) || defined(__i386__)
        __builtin_ia32_pause();
#else
        __asm__ volatile("" ::: "memory");
#endif
    }

#if !defined(__SANITIZE_ADDRESS__)
    inline void wbinvd() noexcept {
#if defined(__x86_64__) || defined(__i386__)
        __asm__ volatile("wbinvd" ::: "memory");
#endif
    }
#endif

}  // namespace syle::hv_native
#endif /* SYLE_HV_NATIVE_CACHE_OPS_HPP */
