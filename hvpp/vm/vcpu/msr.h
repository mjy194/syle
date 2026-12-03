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

#endif /* SYLE_VM_VCPU_MSR_H */
