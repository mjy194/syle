#ifndef SYLE_VMX_CTX_HPP
#define SYLE_VMX_CTX_HPP
#include <stdint.h>

#define LVP_MAX_FIELDS 96u

struct lvp_caps {
        uint64_t pin, primary, secondary, entry, exit, ept;
        uint64_t cr0_fixed0, cr0_fixed1, cr4_fixed0, cr4_fixed1;
        unsigned physical_bits, timer_shift;
        bool want_wbinvd; /* Must be true; no executable downgrade profile. */
};

struct lvp_field {
        uint32_t encoding;
        uint64_t value;
};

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

enum vmx_memory_role : uint8_t { VMX_MEMORY_RAM, VMX_MEMORY_EPT, VMX_MEMORY_VMXON, VMX_MEMORY_VMCS };
using vmx_role_allocate_fn = uint64_t (*)(void *, vmx_memory_role);

struct vmx_memory_ops {
        void *context{};
        uint64_t (*allocate)(void *){};
        bool (*release)(void *, uint64_t){};
        void *(*map)(void *, uint64_t){};
        bool (*writeback)(void *, uint64_t){};
};

struct vmx_host {
        uint64_t cr0{}, cr3{}, cr4{}, flags{};
        uint64_t fs_base{}, gs_base{}, tr_base{}, gdt_base{}, idt_base{};
        uint64_t pat{}, efer{}, sysenter_esp{}, sysenter_eip{}, debugctl{}, dr7{};
        uint32_t sysenter_cs{}, tr_access{}, tr_limit{};
        uint16_t es{}, cs{}, ss{}, ds{}, fs{}, gs{}, tr{}, gdt_limit{}, idt_limit{};
};

struct vmx_ops {
        void *context{};
        unsigned physical_bits{};
        bool intel_vmx{};
        bool (*capture)(void *, vmx_host *){};
        bool (*read_msr)(void *, uint32_t, uint64_t *){};
        bool (*vmxon)(void *, uint64_t){};
        bool (*vmclear)(void *, uint64_t){};
        bool (*vmptrld)(void *, uint64_t){};
        bool (*vmwrite)(void *, uint32_t, uint64_t){};
        bool (*invept)(void *, uint64_t){};
        bool (*vmxoff)(void *){};
};

/* Zero-init, large object: static/heap only. Guest RAM requires successful
 * VMCS/EPT detach on every owner (or full close) before release. Failure
 * retains ownership; clearing only one VMCS does not drain other users.
 * Cross-owner/duplicate allocation sets quarantined before mapping/zeroing.
 * Quarantined tokens are never automatically freed: allocator ownership must
 * be reconciled externally before reuse; open/close remain rejected. */
struct vmx_ctx {
        struct vmx_host host;
        struct lvp_caps caps;
        struct lvp_plan plan;
        uint64_t basic;
        struct vmx_cpu_resource cpu;
        struct vmx_vmcs_resource vmcs;
        bool ready, quarantined;
        /* CREATE diagnosis: 1 guard,2 caps,3 capture,4 plan,5 pages,6 VMXON,
         * 7 VMCLEAR/VMPTRLD,8 guest writes,9 host writes,10 ready. */
        unsigned open_stage;
};

/* State-only context and its lifetime binding are deliberately distinct:
 * vmx_ctx stores architectural/resource state; vmx_session owns injected
 * CPU and memory callbacks until VMX teardown completes. */
struct vmx_session : vmx_ctx {
        vmx_ops ops{};
        vmx_memory_ops memory{};
};

/* Initialize an exclusively owned, inactive VMX control page. Caller MUST
 * reject aliases with Guest memory, EPT and other control pages first. This
 * helper validates the hardware address limit, establishes WB, maps, zeros
 * and writes the revision; it never allocates or releases the page. basic
 * must come from validated IA32_VMX_BASIC, physical_bits from CPU discovery. */
bool vmx_region_initialize(uint64_t page, uint64_t basic, unsigned physical_bits, const vmx_memory_ops *);
/* Internal hardware transitions over already validated, initialized control
 * pages on the owning pinned CPU. No allocation, Guest loading or cleanup.
 * Enable failure retains an inactive CPU; select failure retains VMXON and
 * the VMCS page, possibly cleared but not current. Neither authorizes entry.
 * These are initial binding operations, not a detach/rebind or migration API. */
bool vmx_cpu_enable(vmx_cpu_resource *, const vmx_ops *);
bool vmx_vmcs_select(const vmx_cpu_resource *, vmx_vmcs_resource *, const vmx_ops *);
/* Internal pinned-CPU operations shared by firmware and direct-kernel loaders.
 * owner must be validated and bound before use. Capture follows capability
 * discovery; return-state programming requires the intended VMCS current.
 * A failed write may leave a partial VMCS: callers retain ownership and must
 * not enter it until complete reprogramming or successful teardown. */
bool vmx_host_read_caps(struct vmx_session *);
bool vmx_host_capture(struct vmx_session *);
/* Program the prepared Guest field plan into the selected VMCS. This does
 * not capture/program host state or mark the execution context ready. */
bool vmx_vmcs_program_guest(struct vmx_session *);
bool vmx_host_program_return(struct vmx_session *, uint64_t rsp, uint64_t rip);

#endif /* SYLE_VMX_CTX_HPP */
