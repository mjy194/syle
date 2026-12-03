#ifndef SYLE_LINUX_VCPU_HOST_H
#define SYLE_LINUX_VCPU_HOST_H
#ifdef __cplusplus
extern "C" {
#endif
#include "arch/x86/vmx/host.h"
#include "linux_vcpu_prepare.h"
#include "guest_memory_role.h"
bool lvh_open(struct lvh_context*,const struct lvh_ops*,const struct linux_guest_memory*,uint64_t exit_rsp,uint64_t exit_rip);
/* Additive opt-in VMXON/VMCS allocation-site roles. Callback uses
 * ops.memory.context; memory.allocate may be NULL. Existing lifecycle and
 * quarantine/release requirements remain unchanged; no DMA admission implied. */
bool lvh_open_roles(struct lvh_context*,const struct lvh_ops*,const struct linux_guest_memory*,uint64_t exit_rsp,uint64_t exit_rip,sg_allocate_role_fn);
/* Create a new primary VMCS after release_vmcs, retaining this pinned CPU's
 * VMXON and immutable owner callbacks. Caller excludes all execution, owns
 * the new Guest memory/EPT, and satisfies the original host-state contract.
 * Success alone grants ready. Failure never VMXOFFs or frees resources:
 * release_vmcs must succeed before retry, or close tears down the CPU too.
 * Quarantine requires external ownership reconciliation. Other VMCSs and
 * remote users of either Guest address space must be excluded separately. */
bool lvh_rebind_vmcs(struct lvh_context*,const struct linux_guest_memory*,uint64_t exit_rsp,uint64_t exit_rip);
bool lvh_rebind_vmcs_roles(struct lvh_context*,const struct linux_guest_memory*,uint64_t exit_rsp,uint64_t exit_rip,sg_allocate_role_fn);
#ifdef __cplusplus
}
#endif
#endif
