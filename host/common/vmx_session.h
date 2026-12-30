#ifndef SYLE_HOST_VMX_SESSION_H
#define SYLE_HOST_VMX_SESSION_H
/* No libc/OS headers: usable by Linux, WDK and the host test runner. */
#include "../../include/syle/vmx_gate.h"
#include "uapi_common.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYLE_HOST_ABI SYLE_HOST_UAPI_VERSION
enum syle_vmx_step {
    SYLE_STEP_GATE = 1, SYLE_STEP_VMXON, SYLE_STEP_CLEAR,
    SYLE_STEP_LOAD, SYLE_STEP_VERIFY, SYLE_STEP_RELEASE, SYLE_STEP_DONE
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
    /* Returns 0 on VMXOFF success, non-zero hardware status on failure.
     * On failure, caller must quarantine and retain VMXON/VMCS pages. */
    unsigned (*off)(void *);
};
unsigned syle_vmx_gate(const struct syle_vmx_caps *, syle_u64, syle_u64);
/* Caller owns two distinct zeroed WB pages and stays on one CPU with IRQs
 * disabled for this entire call. No VM entry, DMA or persistent VMX ownership.
 * If r->error == SYLE_QUARANTINED, caller MUST NOT free the VMXON/VMCS pages. */
void syle_vmx_cycle(const struct syle_vmx_caps *, syle_u64, syle_u64,
                    const struct syle_vmx_ops *, struct syle_vmx_result *);

#ifdef __cplusplus
}
#endif
#endif
