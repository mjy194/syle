#ifndef SYLE_HV_VMX_NESTED_INSN_H
#define SYLE_HV_VMX_NESTED_INSN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nested_vmx.h"
#include "vmx_nested_engine.h"

#ifdef __cplusplus
extern "C++" {
    extern "C" {
#endif

    /* Narrow vendor-local host I/O table for the compiled C++20 L1 VMX instruction executor.
     * Isolates all L1 VMX instruction semantics (VMXON..INVVPID, VMCS12 parking, Windows PMU/VPID
     * entry checks) from firmware.c globals. */
    struct vmx_nested_glue;
    struct vmx_nested_insn_io {
            void *ctx;
            struct nvmx *vmcs;
            struct nvmx *parked_vmcs;
            unsigned parked_count;
            uint64_t *last_field;
            uint64_t *vmx_ops_counter;
            struct vmx_nested_caps_config caps;
            bool l1_vmxe_active;
            bool l1_ia32e;
            bool l1_pic_active;

            bool (*vmcs_read)(void *ctx, uint32_t field, uint64_t *out);
            bool (*vmcs_write)(void *ctx, uint32_t field, uint64_t value);
            bool (*gpr_read)(void *ctx, unsigned reg, uint64_t *out);
            bool (*gpr_write)(void *ctx, unsigned reg, uint64_t value);
            bool (*cs_identity)(void *ctx, uint64_t cs, uint64_t ar);
            size_t (*fetch_insn)(void *ctx, uint64_t rip, uint8_t out[15]);
            bool (*translate_gva)(void *ctx, uint64_t ea, bool write, uint64_t *gpa_out);
            bool (*ram_range)(void *ctx, uint64_t gpa, size_t len);
            bool (*read_ram)(void *ctx, uint64_t gpa, void *out, size_t len);
            bool (*write_ram)(void *ctx, uint64_t gpa, const void *src, size_t len);
            bool (*other_cpu_owns_region)(void *ctx, uint64_t page);
            // Borrowed for a synchronous instruction; pure MSR queries do not use it.
            const struct vmx_nested_glue *execution;
    };

    /* Execute an intercepted L1 VMX instruction (reasons 19..27, 50, 53). */
    bool vmx_nested_execute_root_insn(const struct vmx_nested_insn_io *io, uint64_t reason, uint64_t rip,
                                      uint64_t len, uint64_t qualification, uint64_t flags);

    /* Read an intercepted L1 nested MSR (0x1d9, 0x277, or 0x480..0x492). */
    bool vmx_nested_read_msr_value(const struct vmx_nested_insn_io *io, uint32_t msr, uint64_t *value);

#ifdef __cplusplus
    }
#endif

#ifdef __cplusplus
#include <cstdint>


namespace syle::vmx {

    /* Freestanding C++20 L1 VMX instruction executor & VMCS12 parking/switch engine. */
    [[nodiscard]] bool execute_root_instruction(const vmx_nested_insn_io &io, uint64_t reason, uint64_t rip,
                                                uint64_t len, uint64_t qualification, uint64_t flags) noexcept;

    [[nodiscard]] bool read_nested_msr(const vmx_nested_insn_io &io, uint32_t msr, uint64_t &value) noexcept;

}  // namespace syle::vmx
}
#endif /* __cplusplus */

#endif /* SYLE_HV_VMX_NESTED_INSN_H */
