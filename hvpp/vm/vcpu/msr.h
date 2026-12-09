#ifndef SYLE_VM_VCPU_MSR_H
#define SYLE_VM_VCPU_MSR_H

#include "state.h"

/* Restricted long-mode instruction profile: CPL0, unprefixed length 2 and
 * canonical48 addresses. Feature bits describe Guest CPUID, not raw host CPUID.
 * Only Guest VMCS/software banks are touched. Apply failure can leave partial
 * VMCS writes: caller must stop. RIP commits before publishing GPR/MSR changes.
 * Caller verifies a real exit, current CPL, no pending/vectoring event, and
 * excludes concurrent entries/reentry. The pure GS staging helper has no effects. */
#ifdef __cplusplus
extern "C++" {
    extern "C" {
#endif

    /* 1. Long-mode syscall/SWAPGS/FS_BASE MSR bank (from msr_bank.h) */
    bool lmbr_apply(uint64_t gpr[15], uint64_t rip, unsigned cpl, uint64_t reason, unsigned length, uint32_t basic_edx,
                    uint32_t extended_edx, uint64_t guest_fs, struct lvs_state *, void *,
                    bool (*write_vmcs)(void *, uint32_t, uint64_t));

    /* 2. IA32_GS_BASE staged emulation & commit (from gs_msr_stage.h + gs_msr.h) */
    struct lvm_gs_state {
            uint64_t rax, rcx, rdx, rip, gs_base;
            unsigned cpl;
    };

    struct lvm_gs_change {
            struct lvm_gs_state next;
            bool write_vmcs;
            uint32_t field;
            uint64_t value;
    };

    bool lvm_gs_emulate(const struct lvm_gs_state *, uint64_t exit_reason, unsigned instruction_length,
                        struct lvm_gs_change *);
    bool lgsc_apply(uint64_t gpr[15], uint64_t rip, uint64_t gs, unsigned cpl, uint64_t reason, unsigned length,
                    void *ctx, bool (*write)(void *, uint32_t, uint64_t));

    /* 3. SYSENTER MSRs (from sysenter_msr.h) */
    bool lse_apply(uint64_t gpr[15], uint64_t rip, unsigned cpl, uint64_t reason, unsigned length, uint32_t basic_edx,
                   uint32_t ext_edx, void *read_ctx, bool (*read)(void *, uint32_t, uint64_t *), void *write_ctx,
                   bool (*write)(void *, uint32_t, uint64_t));

#ifdef __cplusplus
    }
#endif


#ifdef __cplusplus
#include <stdint.h>

namespace syle {

    // Decoded RDMSR/WRMSR operand view. The caller supplies a verified VM exit and
    // guest CPL. This instruction profile uses 48-bit canonical addresses and an
    // unprefixed instruction; address width is not inferred from the host CPU.
    class msr_instruction {
        public:
            constexpr msr_instruction(uint64_t rax, uint64_t rcx, uint64_t rdx, uint64_t rip, unsigned cpl,
                                      uint64_t reason, unsigned length)
                : _value((uint64_t(uint32_t(rdx)) << 32) | uint32_t(rax)),
                  _rip(rip),
                  _reason(reason),
                  _index(uint32_t(rcx)),
                  _cpl(cpl),
                  _length(length) {}

            static constexpr bool canonical(uint64_t address) {
                return (address >> 47) == 0 || (address >> 47) == 0x1ffff;
            }

            constexpr bool valid() const {
                return _cpl == 0 && (_reason == 31 || _reason == 32) && _length == 2 && canonical(_rip) &&
                       _rip <= UINT64_MAX - 2 && canonical(_rip + 2);
            }

            constexpr bool writes() const {
                return _reason == 32;
            }

            constexpr uint32_t index() const {
                return _index;
            }

            constexpr uint64_t value() const {
                return _value;
            }

            constexpr uint64_t next_rip() const {
                return _rip + 2;
            }

        private:
            uint64_t _value, _rip, _reason;
            uint32_t _index;
            unsigned _cpl, _length;
    };

}  // namespace syle
}
#endif /* __cplusplus */

#endif /* SYLE_VM_VCPU_MSR_H */
