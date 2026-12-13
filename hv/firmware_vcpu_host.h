#ifndef SYLE_FIRMWARE_VCPU_HOST_H
#define SYLE_FIRMWARE_VCPU_HOST_H
#ifdef __cplusplus
extern "C" {
#endif
#include "arch/x86/vmx/host.h"
#include "firmware_vcpu_plan.h"
#include "firmware_memory.h"
/* Separate reset firmware opener; Linux opener is unchanged. All lvh_ops
 * ownership, pinning, failure and native host-state contracts also apply.
 * Close with lvh_close, or retain the CPU using lvh_release_vmcs. Firmware
 * backing requires all VMCS/EPT users detached, including remote/nested users. */
bool fwh_open(struct lvh_context*,const struct lvh_ops*,const struct firmware_memory*,uint64_t,uint64_t);
/* Same retained-CPU rebind and failure ownership contract as lvh_rebind_vmcs. */
bool fwh_rebind_vmcs(struct lvh_context*,const struct firmware_memory*,uint64_t rsp,uint64_t rip);
bool fwh_rebind_borrowed_vmcs(struct lvh_context*,const struct firmware_memory*,uint64_t rsp,uint64_t rip,uint64_t borrowed_vmcs_pa);
/* Caller owns the current, cleared VMCS on the same pinned CPU as context. */
bool fwh_program_reset(struct lvh_context*,uint64_t rsp,uint64_t rip);
#ifdef __cplusplus
}
#endif
#endif
