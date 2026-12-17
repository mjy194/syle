#ifndef SYLE_VMX_HOST_H
#define SYLE_VMX_HOST_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define LVP_MAX_FIELDS 96u
struct lvp_caps {
 uint64_t pin,primary,secondary,entry,exit,ept;
 uint64_t cr0_fixed0,cr0_fixed1,cr4_fixed0,cr4_fixed1;
 unsigned physical_bits,timer_shift;
 bool want_wbinvd; /* Must be true; no executable downgrade profile. */
};
struct lvp_field {uint32_t encoding; uint64_t value;};
struct lvp_plan {
 struct lvp_field fields[LVP_MAX_FIELDS];
 unsigned count;
 uint64_t gpr[15]; /* vmx_guest_registers order; initial values supplied by loader */
};
/* Owned by one pinned host CPU. The region stays allocated until VMXOFF. */
struct vmx_cpu_resource {
    uint64_t page;
    bool active;
};
/* Owned by one vCPU, with an EPT context supplied by its VM. detached is a
 * teardown receipt, not permission to enter: VMCLEAR loses launch state.
 * A failed clear/invalidation must retain this object and its backing pages. */
struct vmx_vmcs_resource {
    uint64_t page, eptp;
    bool detached;
    bool borrowed;
};

enum syle_page_role {
    SYLE_PAGE_ROLE_GUEST_RAM = 0,
    SYLE_PAGE_ROLE_STAGE2_TABLE = 1,
    SYLE_PAGE_ROLE_HOST_VIRT_AREA = 2,
    SYLE_PAGE_ROLE_VCPU_CONTROL_BLOCK = 3
};

enum sg_memory_role {
    SG_MEMORY_RAM = SYLE_PAGE_ROLE_GUEST_RAM,
    SG_MEMORY_EPT = SYLE_PAGE_ROLE_STAGE2_TABLE,
    SG_MEMORY_VMXON = SYLE_PAGE_ROLE_HOST_VIRT_AREA,
    SG_MEMORY_VMCS = SYLE_PAGE_ROLE_VCPU_CONTROL_BLOCK
};

typedef uint64_t (*sg_allocate_role_fn)(void *, enum sg_memory_role);

struct sg_memory_ops {
    void *context;
    uint64_t (*allocate)(void *);
    bool (*release)(void *, uint64_t);
    void *(*map)(void *, uint64_t);
    bool (*writeback)(void *, uint64_t);
};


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

/* Initialize an exclusively owned, inactive VMX control page. Caller MUST
 * reject aliases with Guest memory, EPT and other control pages first. This
 * helper validates the hardware address limit, establishes WB, maps, zeros
 * and writes the revision; it never allocates or releases the page. basic
 * must come from validated IA32_VMX_BASIC, physical_bits from CPU discovery. */
bool vmx_region_initialize(uint64_t page, uint64_t basic, unsigned physical_bits,
                           const struct sg_memory_ops *);
/* Internal hardware transitions over already validated, initialized control
 * pages on the owning pinned CPU. No allocation, Guest loading or cleanup.
 * Enable failure retains an inactive CPU; select failure retains VMXON and
 * the VMCS page, possibly cleared but not current. Neither authorizes entry.
 * These are initial binding operations, not a detach/rebind or migration API. */
bool vmx_cpu_enable(struct vmx_cpu_resource *, const struct lvh_ops *);
bool vmx_vmcs_select(const struct vmx_cpu_resource *,
                     struct vmx_vmcs_resource *, const struct lvh_ops *);
/* Internal pinned-CPU operations shared by firmware and direct-kernel loaders.
 * owner must be validated and bound before use. Capture follows capability
 * discovery; return-state programming requires the intended VMCS current.
 * A failed write may leave a partial VMCS: callers retain ownership and must
 * not enter it until complete reprogramming or successful teardown. */
bool vmx_host_read_caps(struct lvh_context *);
bool vmx_host_capture(struct lvh_context *);
/* Program the prepared Guest field plan into the selected VMCS. This does
 * not capture/program host state or mark the execution context ready. */
bool vmx_vmcs_program_guest(struct lvh_context *);
bool vmx_host_program_return(struct lvh_context *, uint64_t rsp, uint64_t rip);

#ifdef __cplusplus
}
#endif
#endif
