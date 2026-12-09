#ifndef SYLE_HV_BACKEND_OPS_HPP
#define SYLE_HV_BACKEND_OPS_HPP

#include <cstdint>

#include "abi/exit_kind.h"
#include "abi/hw_field.h"

namespace syle {

    enum class hv_vendor : uint8_t {
        unknown = 0,
        intel_vmx = 1,
        amd_svm = 2
    };

    /* Static constinit hardware backend descriptor (zero RTTI, zero heap).
     * Selected once at host initialization via CPUID vendor/capability detection. */
    struct hv_backend_ops {
            hv_vendor vendor{hv_vendor::unknown};
            const char *name{};
            bool (*probe_supported)() noexcept {};
            /* Translate logical hw_field to backend-native encoding (VMCS field or VMCB offset). */
            bool (*encode_field)(syle_hw_field field, uint32_t &out_native_id) noexcept {};
            /* Reverse-translate backend-native encoding to logical hw_field (if mapped). */
            syle_hw_field (*decode_field)(uint32_t native_id) noexcept {};
            /* Normalize backend-native exit reason (VMX basic reason or SVM EXITCODE) into syle_hv_exit_kind. */
            syle_hv_exit_kind (*classify_exit)(uint64_t raw_reason) noexcept {};
            /* Return true if MSR belongs to this vendor's hardware virtualization control range. */
            bool (*is_virt_msr)(uint32_t msr) noexcept {};
            /* Invalidate Stage-2 TLB/paging translations on the current physical CPU. */
            bool (*invalidate_stage2_local)(uint64_t root_pointer, bool global) noexcept {};
            /* Whether this vendor backend provides a nested virtualization engine. */
            bool supports_nested{false};
    };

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

}  // namespace syle
#endif /* SYLE_HV_BACKEND_OPS_HPP */
