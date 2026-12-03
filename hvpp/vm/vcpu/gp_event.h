#ifndef SYLE_VCPU_GP_EVENT_H
#define SYLE_VCPU_GP_EVENT_H
#ifdef __cplusplus
extern "C" {
#endif
#include <stdbool.h>
#include <stdint.h>
struct vcpu_gp_event {bool pending,failed,busy;};
/* Stage an already admitted #GP(0) on the selected stopped VMCS. Caller
 * validates the exit, flags, event availability and delivery prerequisites.
 * RF/error/length precede the valid event write; RIP is unchanged. Reentry
 * or any partial write poisons this state and forbids replay. This does not
 * apply the strict adapter's instruction/IDT/frame or RIP-history policy. */
bool vcpu_gp_stage(struct vcpu_gp_event*,uint64_t flags,void*,bool(*)(void*,uint32_t,uint64_t));
/* Verify a pending #GP(0) still owns the selected stopped VMCS entry fields.
 * No pending event needs no VMCS reads. Read failure/mismatch retains pending;
 * reentry poisons the receipt. Caller checks its activity/interrupt policy. */
bool vcpu_gp_entry(struct vcpu_gp_event*,void*,bool(*)(void*,uint32_t,uint64_t*));
/* Clear a pending injection after the caller proves delivery completion and
 * supplies the observed vectoring/interruption fields. Missing proof or active
 * delivery retains pending without writes; reentry poisons even without proof.
 * A partial clear or reentry retains
 * pending and poisons the state; only all three successful writes release it. */
bool vcpu_gp_complete(struct vcpu_gp_event*,bool proven,uint32_t vectoring,uint32_t interruption,void*,bool(*)(void*,uint32_t,uint64_t));
#ifdef __cplusplus
}
#endif
#endif
