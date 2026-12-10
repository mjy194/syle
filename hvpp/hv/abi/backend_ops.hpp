#ifndef SYLE_HV_BACKEND_OPS_HPP
#define SYLE_HV_BACKEND_OPS_HPP

#include <cstdint>

#include "../hv_types.hpp"
#include "exit_kind.h"
#include "hw_field.h"

namespace syle::abi {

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


}  // namespace syle::abi
#endif /* SYLE_HV_BACKEND_OPS_HPP */
