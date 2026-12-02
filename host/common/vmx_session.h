#ifndef SYLE_HOST_VMX_SESSION_H
#define SYLE_HOST_VMX_SESSION_H
/* No libc/OS headers: usable by Linux, WDK and the host test runner. */
typedef unsigned long long syle_u64;
typedef unsigned int syle_u32;
#define SYLE_HOST_ABI 1u
#define SYLE_VMXE (1ull << 13)
enum syle_vmx_step {
    SYLE_STEP_GATE = 1, SYLE_STEP_VMXON, SYLE_STEP_CLEAR,
    SYLE_STEP_LOAD, SYLE_STEP_VERIFY, SYLE_STEP_RELEASE, SYLE_STEP_DONE
};
enum syle_vmx_error {
    SYLE_OK, SYLE_NOT_INTEL_VMX, SYLE_HYPERVISOR_PRESENT,
    SYLE_FEATURE_UNLOCKED, SYLE_FIRMWARE_DISABLED, SYLE_BAD_BASIC,
    SYLE_ALREADY_OWNED, SYLE_CR0_INVALID, SYLE_CR4_INVALID,
    SYLE_BAD_ADDRESS, SYLE_INSTRUCTION_FAILED, SYLE_CURRENT_MISMATCH
};
struct syle_vmx_caps {
    syle_u64 feature, basic, cr0, cr4, cr0_fixed0, cr0_fixed1, cr4_fixed0, cr4_fixed1;
    syle_u32 intel_vmx, hypervisor, physical_bits;
};
struct syle_vmx_result {
    syle_u32 abi, step, error, instruction_status;
    syle_u32 cpu, reserved;
    syle_u64 basic;
};
struct syle_vmx_ops {
    void *ctx;
    void (*cr4)(void *, syle_u64);
    unsigned (*on)(void *, syle_u64);
    unsigned (*clear)(void *, syle_u64);
    unsigned (*load)(void *, syle_u64);
    unsigned (*read_current)(void *, syle_u64 *);
    /* Must return only after VMXOFF succeeds; fail-stop otherwise. */
    void (*off)(void *);
};
unsigned syle_vmx_gate(const struct syle_vmx_caps *, syle_u64, syle_u64);
/* Caller owns two distinct zeroed WB pages and stays on one CPU with IRQs
 * disabled for this entire call. No VM entry, DMA or persistent VMX ownership. */
void syle_vmx_cycle(const struct syle_vmx_caps *, syle_u64, syle_u64,
                    const struct syle_vmx_ops *, struct syle_vmx_result *);
#endif
