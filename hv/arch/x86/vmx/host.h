#ifndef SYLE_VMX_HOST_H
#define SYLE_VMX_HOST_H
#ifdef __cplusplus
extern "C" {
#endif
#include "field_plan.h"
#include "resources.h"
#include "../../../memory/ops.h"
struct lvh_host {
 uint64_t cr0,cr3,cr4,flags,fs_base,gs_base,tr_base,gdt_base,idt_base;
 uint64_t pat,efer,sysenter_esp,sysenter_eip,debugctl,dr7;
 uint32_t sysenter_cs,tr_access,tr_limit;
 uint16_t es,cs,ss,ds,fs,gs,tr,gdt_limit,idt_limit;
};
/* Callback model, not a native privileged implementation. capture must inspect
 * valid resident GDT/TSS descriptors and report the exact same pinned CPU.
 * Memory allocator guarantees distinct exclusively owned pages, disjoint from
 * guest RAM/EPT and other kernel objects; callbacks/context remain alive.
 * Native entry backend must restore original GDT/IDT limits before C return.
 * Caller supplies verified Intel VMX CPUID and physical_bits, enabled VMXE,
 * ring0 IRQ/DF clear, no other live VMX session, and stable inputs/callbacks.
 * read_msr must contain #GP/#UD. vmxon/vmptrld failure means no state change;
 * vmxoff false MUST mean CPU remains in VMX operation, with no successful
 * VMXOFF hidden by a later check. Unknown completion is not representable:
 * backend must fatal-stop/reconcile, never return false then blindly retry.
 * All other failures retain ownership until explicitly retried. Backend must
 * preserve host architectural state on every entry before C use (not here).
 */
struct lvh_ops {
 void *context;
 struct sg_memory_ops memory;
 unsigned physical_bits;
 bool intel_vmx;
 bool (*capture)(void*,struct lvh_host*);
 bool (*read_msr)(void*,uint32_t,uint64_t*);
 bool (*vmxon)(void*,uint64_t);
 bool (*vmclear)(void*,uint64_t);
 bool (*vmptrld)(void*,uint64_t);
 bool (*vmwrite)(void*,uint32_t,uint64_t);
 bool (*invept)(void*,uint64_t);
 bool (*vmxoff)(void*);
};
/* Zero-init, large object: static/heap only. Guest RAM requires successful
 * VMCS/EPT detach on every owner (or full close) before release. Failure
 * retains ownership; clearing only one VMCS does not drain other users.
 * Cross-owner/duplicate allocation sets quarantined before mapping/zeroing.
 * Quarantined tokens are never automatically freed: allocator ownership must
 * be reconciled externally before reuse; open/close remain rejected. */
struct lvh_context {
 struct lvh_ops owner;
 struct lvh_host host;
 struct lvp_caps caps;
 struct lvp_plan plan;
 uint64_t basic;
 struct vmx_cpu_resource cpu;
 struct vmx_vmcs_resource vmcs;
 bool ready,quarantined;
 /* CREATE diagnosis: 1 guard,2 caps,3 capture,4 plan,5 pages,6 VMXON,
  * 7 VMCLEAR/VMPTRLD,8 guest writes,9 host writes,10 ready. */
 unsigned open_stage;
};
/* Enable a pinned CPU without a Guest or VMCS. Caller has already enabled
 * VMXE and supplies exclusively owned host allocation and stable callbacks;
 * no Guest ownership inventory is available at this boundary. Successful
 * acquisition leaves ready=false and vmcs.detached=true, permitting a later
 * firmware/Linux rebind. Failure retains any allocated page for close;
 * callers must close before retry and never discard a partial context.
 * No VMCS/EPT operation or Guest allocation occurs here. */
bool lvh_open_cpu(struct lvh_context *,const struct lvh_ops *);
/* Clear this VMCS and invalidate its EPT context, retaining VMX operation
 * and both page allocations. Same pinned/exclusive caller as close; exclude
 * all users of the shared EPT before calling. Does not drain other VMCSs.
 * No entry or raw rebind after detach; release the page before rebind_vmcs.
 * Failed detach retains ownership; successful repetition does no VMX work. */
bool lvh_detach_vmcs(struct lvh_context*);
/* Detach and release only the primary VMCS while retaining VMXON on this
 * pinned CPU. Caller excludes every use of this VMCS and its EPT, including
 * remote execution, and must not require a post-VMXOFF barrier before freeing
 * this control page. Failure preserves page ownership; successful detach is
 * retained across allocator failure. Repetition while VMXON is active is
 * idempotent. Entry remains forbidden until an explicit rebind_vmcs succeeds;
 * close can instead stop VMXON and release its page. This does not release
 * Guest RAM or other VMCSs. */
bool lvh_release_vmcs(struct lvh_context*);
/* Disable this pinned CPU session without freeing control pages. Excludes
 * entry exactly as close does. Failed VMCLEAR/INVEPT/VMXOFF retains ownership
 * and may be retried; successful repeated calls execute no VMX instructions.
 * This still drains the session as a whole, not one VMCS on a shared CPU.
 * Use close (or close_with_barrier) afterward to release owned pages. */
bool lvh_quiesce(struct lvh_context*);
bool lvh_close(struct lvh_context*);
/* Internal trusted opt-in close seam, not a caller-supplied quiescence receipt.
 * Calls barrier only after successful VMXOFF (or when VMX was never active),
 * before any control-page free. Barrier failure retains pages with active=false;
 * retry repeats barrier, NOT VMX instructions. Fixed callback/context must be
 * bound by the controller before publication and remain immutable; barrier
 * must be idempotent (also after partial unpin/free), must not directly free
 * pages, reenter/mutate host/session or restore CR4.
 * Caller excludes entry, scoped mappings and async producers independently.
 * No DMA/NMI quiescence is established by this API. Null barrier is rejected.
 * Legacy close and automatic open-failure cleanup remain unchanged. */
bool lvh_close_with_barrier(struct lvh_context *,bool (*)(void *),void *);

#ifdef __cplusplus
}
#endif
#endif
