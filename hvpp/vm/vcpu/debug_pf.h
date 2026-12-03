#ifndef SYLE_VCPU_DEBUG_PF_H
#define SYLE_VCPU_DEBUG_PF_H
#ifdef __cplusplus
extern "C" {
#endif
#include <stdbool.h>
#include <stdint.h>
/* Debugger interception and reinjection receipt for one stopped vCPU.
 * This instrumentation is separate from the guest debug-register model. */
struct vcpu_debug_pf { bool armed, pending, failed, busy; uint32_t error; };
/* Change only the debugger PF interception controls on a stopped VMCS.
 * Publish armed last; preserve other exception bits and any pending receipt.
 * A failed read has no effects and may be retried. Partial writes or reentry
 * poison the receipt and prohibit entry until teardown. */
bool vcpu_debug_pf_configure(struct vcpu_debug_pf *s,bool wanted,
 void *ctx,bool(*read)(void*,uint32_t,uint64_t*),bool(*write)(void*,uint32_t,uint64_t));
/* Caller validates the intercepted PF and owns the selected stopped VMCS.
 * Publish error/pending only after the valid event write succeeds. CR2 is
 * published by the caller after success; a partial submission forbids entry. */
bool vcpu_debug_pf_stage(struct vcpu_debug_pf *s,uint64_t flags,
 uint32_t error,void *ctx,bool(*write)(void*,uint32_t,uint64_t));
/* Verify the pending debugger PF still owns entry info/error/length.
 * Read failure/mismatch retains pending; synchronous reentry poisons it. */
bool vcpu_debug_pf_entry(struct vcpu_debug_pf*,void*,bool(*)(void*,uint32_t,uint64_t*));
/* Caller proves VM-entry and host restoration. Active vectoring requires a
 * separate redelivery path; retain ownership without clearing. Partial writes
 * and synchronous reentry poison this receipt until VMCS teardown. */
bool vcpu_debug_pf_complete(struct vcpu_debug_pf *s,bool proven,
 uint64_t vector,void *ctx,bool(*write)(void*,uint32_t,uint64_t));
#ifdef __cplusplus
}
#endif
#endif
