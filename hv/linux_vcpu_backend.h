#ifndef SYLE_LINUX_VCPU_BACKEND_H
#define SYLE_LINUX_VCPU_BACKEND_H
#ifdef __cplusplus
extern "C" {
#endif
#include <stddef.h>
#include "arch/x86/vmx/host.h"
#include "arch/x86/vmx/active_vmcs.h"
struct lvb_context { unsigned physical_bits,apic_id; bool bound,active,owned,ap; uint64_t root,current; struct vmx_active_vmcs active_vmcs; };
/* Each backend records successful VMCS loads until VMCLEAR, including VMCSs
 * left active by a switch. At most VMX_ACTIVE_VMCS_LIMIT pages can be active
 * per backend; a full set rejects a new load before touching hardware.
 * VMXOFF requires both no current VMCS and an empty active set.
 * Trusted pinned BSP, CPL0, IF/DF clear, no existing VMX owner. No AP started.
 * Bind does not allocate, enable VMXE, or execute VMX. Caller enables VMXE
 * before lvh_open and restores original CR4 only AFTER successful lvh_close.
 * All callbacks and descriptor storage remain resident/immutable; GDT/TSS
 * belong to the kernel. Debug GD must already be clear before capture.
 * Native exact MSR #GP/#UD hook must be installed. VMX instructions rely on
 * checked architectural preconditions; unexpected faults are fatal, never
 * converted to success or ownership release. CF/ZF failures retain state.
 * All reachable code must be general-registers-only, no-red-zone.
 */
bool lvb_switch_current(struct lvb_context*,uint64_t from,uint64_t to);
bool lvb_bind(struct lvb_context *,const struct sg_memory_ops *,struct lvh_ops *);
/* The pinned controller/worker bind and check identity at their dispatch
 * boundary. Callback execution is exclusive to that CPU for the session. */
bool lvb_bind_owned(struct lvb_context *,const struct sg_memory_ops *,struct lvh_ops *,bool ap);
bool lvb_is_owner(const struct lvb_context *);
/* State-only capture admission. CPU identity, CPL/flags, VMXE and actual
 * descriptors must still be validated by the native capture callback.
 * Retained VMXON is allowed only after every loaded VMCS was cleared. */
bool lvb_capture_idle(const struct lvb_context *);
/* Reject absent current VMCS before VMREAD; failure leaves output untouched. */
bool lvb_read(struct lvb_context *,uint32_t,uint64_t *);
/* Pure descriptor decoder for validation/tests. limit is inclusive, bytes
 * is the actual readable byte count; does not dereference hardware pointers. */
bool lvb_descriptor(const uint8_t *,size_t,uint16_t,uint16_t,
                    uint32_t *,uint32_t *,uint64_t *);
#ifdef __cplusplus
}
#endif
#endif
