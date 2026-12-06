#ifndef SYLE_VM_CPU_LEGACY_H
#define SYLE_VM_CPU_LEGACY_H

#include "exit_dispatch.h"
#include "runtime_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

enum vm_exit_action syle_vm_ctx_dispatch_cpu_exit(struct syle_vm_handle, const struct vm_exit_info *);
struct lvs_state;
struct guest_apic;
bool syle_vcpu_bind_lapic(struct lvs_state *, struct guest_apic *);
bool syle_vm_ctx_send_ipi(struct syle_vm_handle, uint32_t src, uint32_t dst, uint8_t vec, uint8_t mode);

#ifdef __cplusplus
}
#endif

#endif
