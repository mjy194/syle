#pragma once

#include <hv/hv_types.hpp>

namespace syle {

    /* Detect CPU hardware virtualization vendor from CPUID leaves (x86-64). */
    inline hv_vendor detect_host_vendor() noexcept {
#if defined(__x86_64__) || defined(__i386__)
        uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
        __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
        const bool is_intel = (ebx == 0x756e6547u && edx == 0x49656e69u && ecx == 0x6c65746eu);
        const bool is_amd = (ebx == 0x68747541u && edx == 0x69746e65u && ecx == 0x444d4163u);
        if (is_intel) {
            __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
            return (ecx & (1u << 5)) ? hv_vendor::intel_vmx : hv_vendor::unknown;
        }
        if (is_amd) {
            __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000001u), "c"(0u));
            return (ecx & (1u << 2)) ? hv_vendor::amd_svm : hv_vendor::unknown;
        }
#endif
        return hv_vendor::unknown;
    }

    /* Detect CPU physical address width from CPUID leaf 0x80000008 (x86-64). */
    inline uint8_t detect_phys_addr_bits() noexcept {
#if defined(__x86_64__) || defined(__i386__)
        uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
        __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u), "c"(0u));
        if (eax >= 0x80000008u) {
            __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000008u), "c"(0u));
            const uint8_t bits = static_cast<uint8_t>(eax & 0xffu);
            if (bits >= 36u && bits <= 52u)
                return bits;
        }
#endif
        return 48u;
    }

}  // namespace syle
