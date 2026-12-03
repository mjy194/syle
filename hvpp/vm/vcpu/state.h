#ifndef SYLE_VM_VCPU_STATE_H
#define SYLE_VM_VCPU_STATE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
#define SYLE_LVS_ALIGNAS(n) alignas(n)
    extern "C" {
#else
#define SYLE_LVS_ALIGNAS(n) _Alignas(n)
#endif

    /* =========================================================================
     * 1. Native FX/MSR save area & C execution ABI (from cpu_state.h)
     * ========================================================================= */
#define LVS_MSR_COUNT 6u
    extern const uint32_t lvs_msr_ids[LVS_MSR_COUNT];

    struct lvs_ops {
            void *ctx;
            bool (*save_fx)(void *, uint8_t *);
            bool (*load_fx)(void *, const uint8_t *);
            bool (*read_msr)(void *, uint32_t, uint64_t *);
            bool (*write_msr)(void *, uint32_t, uint64_t);
            bool (*enter)(void *);
    };

    struct lvs_image {
#ifdef SYLE_M2_WINDOWS
                SYLE_LVS_ALIGNAS(64) uint8_t fx[576]; /* Standard XSAVE legacy area and header. */
#else
            SYLE_LVS_ALIGNAS(16) uint8_t fx[512];
#endif

            uint64_t msr[LVS_MSR_COUNT];
    };

    struct lvs_state {
            struct lvs_image host, guest;
            struct lvs_ops owner;
            bool ready, host_dirty, guest_valid;
            void *execution; /* Stable C++ vCPU binding; clear only after execution drains. */
    };

    enum lvs_result {
        LVS_BAD_STATE,
        LVS_CAPTURE_FAILED,
        LVS_ENTRY_FAILED,
        LVS_GUEST_CAPTURE_FAILED,
        LVS_HOST_DIRTY,
        LVS_EXIT
    };

    /* Fresh zeroed/aligned bank; all buffers resident. Caller pins one physical
     * CPU, excludes concurrent entry and callbacks, and uses general-registers-only
     * code. enter=false proves no Guest instruction ran. Host-dirty recovery must
     * use the identical backend; failed Guest capture forbids reentry. VMCS owns
     * EFER/PAT/FS/GS/SYSENTER separately. Windows XSAVE supports x87/SSE only. */
    bool lvs_init(struct lvs_state *);
    enum lvs_result lvs_run(struct lvs_state *, const struct lvs_ops *);
    bool lvs_restore_host(struct lvs_state *, const struct lvs_ops *);

    /* =========================================================================
     * 2. GPR, CR/EFER shadows & VMCS I/O (from registers.h)
     * ========================================================================= */
    struct cpu_control_state {
            uint64_t cr0, cr3, cr4, efer;
            bool ia32e;
    };

    struct cpu_vmcs_io {
            void *context;
            bool (*read)(void *, uint32_t, uint64_t *);
            bool (*write)(void *, uint32_t, uint64_t);
    };

    struct cpu_fixed_bits {
            uint64_t cr0_fixed0, cr0_fixed1, cr4_fixed0, cr4_fixed1;
    };

    bool cpu_gpr_read(const uint64_t[15], unsigned, uint64_t *, void *, bool (*)(void *, uint32_t, uint64_t *));
    bool cpu_gpr_write(uint64_t[15], unsigned, uint64_t, void *, bool (*)(void *, uint32_t, uint64_t));

    /* Partial hardware writes require stop. Software controls publish only after
     * the complete commit; failure does not prove rollback. */
    enum cpu_control_result { CPU_CONTROL_REJECTED, CPU_CONTROL_COMMITTED, CPU_CONTROL_PARTIAL };
    enum cpu_control_result cpu_control_commit(struct cpu_control_state *, const struct cpu_control_state *,
                                               const struct cpu_fixed_bits *, const struct cpu_vmcs_io *);

    /* =========================================================================
     * 3. Architectural register enum & backend (from architecture.h)
     * ========================================================================= */
    enum cpu_register {
        CPU_RAX,
        CPU_RCX,
        CPU_RDX,
        CPU_RBX,
        CPU_RSP,
        CPU_RBP,
        CPU_RSI,
        CPU_RDI,
        CPU_R8,
        CPU_R9,
        CPU_R10,
        CPU_R11,
        CPU_R12,
        CPU_R13,
        CPU_R14,
        CPU_R15,
        CPU_RIP,
        CPU_RFLAGS,
        CPU_CR0,
        CPU_CR2,
        CPU_CR3,
        CPU_CR4,
        CPU_EFER,
        CPU_ES_SELECTOR,
        CPU_CS_SELECTOR,
        CPU_SS_SELECTOR,
        CPU_DS_SELECTOR,
        CPU_FS_SELECTOR,
        CPU_GS_SELECTOR,
        CPU_LDTR_SELECTOR,
        CPU_TR_SELECTOR,
        CPU_ES_BASE,
        CPU_CS_BASE,
        CPU_SS_BASE,
        CPU_DS_BASE,
        CPU_FS_BASE,
        CPU_GS_BASE,
        CPU_LDTR_BASE,
        CPU_TR_BASE,
        CPU_ES_LIMIT,
        CPU_CS_LIMIT,
        CPU_SS_LIMIT,
        CPU_DS_LIMIT,
        CPU_FS_LIMIT,
        CPU_GS_LIMIT,
        CPU_LDTR_LIMIT,
        CPU_TR_LIMIT,
        CPU_ES_ACCESS,
        CPU_CS_ACCESS,
        CPU_SS_ACCESS,
        CPU_DS_ACCESS,
        CPU_FS_ACCESS,
        CPU_GS_ACCESS,
        CPU_LDTR_ACCESS,
        CPU_TR_ACCESS,
        CPU_GDTR_BASE,
        CPU_IDTR_BASE,
        CPU_GDTR_LIMIT,
        CPU_IDTR_LIMIT,
        CPU_DR0,
        CPU_DR1,
        CPU_DR2,
        CPU_DR3,
        CPU_DR6,
        CPU_DR7,
        CPU_DEBUGCTL,
        CPU_PAT,
        CPU_SYSENTER_CS,
        CPU_SYSENTER_ESP,
        CPU_SYSENTER_EIP,
        CPU_STAR,
        CPU_LSTAR,
        CPU_CSTAR,
        CPU_SFMASK,
        CPU_KERNEL_GS_BASE,
        CPU_TSC_AUX,
        CPU_INTERRUPTIBILITY,
        CPU_ACTIVITY,
        CPU_PENDING_DEBUG,
        CPU_XCR0,
        CPU_PMC0,
        CPU_PMC1,
        CPU_PERFEVTSEL0,
        CPU_PERFEVTSEL1,
        CPU_PERF_GLOBAL_CTRL,
        CPU_PERF_GLOBAL_STATUS,
        CPU_PERF_PMI_PENDING,
        CPU_REGISTER_COUNT
    };

    /* Access only on the pinned owner with its VMCS current. identity returns a
     * nonzero VMCS identity, or zero on mismatch; pending edits cannot cross VMCSs.
     * Guest mode/feature policy is admitted by the caller before staging changes. */
    struct cpu_arch_backend {
            struct cpu_vmcs_io vmcs;
            uint64_t (*identity)(void *);
            struct cpu_fixed_bits fixed;
            struct cpu_control_state *controls;
    };

    bool syle_vcpu_bind_architecture(struct lvs_state *, const struct cpu_arch_backend *);
    bool syle_vcpu_read_register(struct lvs_state *, enum cpu_register, uint64_t *);
    bool syle_vcpu_stage_register(struct lvs_state *, enum cpu_register, uint64_t);

    /* =========================================================================
     * 4. Resident state binding (from state_binding.h)
     * ========================================================================= */
    struct lvn_context;
    struct fbd_bank;
    struct vcpu_gp_event;
    struct vcpu_debug_pf;
    struct vcpu_event_commit;

    struct cpu_state_binding {
            struct lvn_context *native;
            struct fbd_bank *debug;
            struct vcpu_gp_event *gp;
            struct vcpu_debug_pf *debug_pf;
            struct vcpu_event_commit *event;
    };

    bool cpu_local_events_valid(const struct vcpu_gp_event *, const struct vcpu_debug_pf *,
                                const struct vcpu_event_commit *);
    bool syle_vcpu_bind_state(struct lvs_state *, const struct cpu_state_binding *);

#ifdef __cplusplus
    }
#endif

#undef SYLE_LVS_ALIGNAS
#endif /* SYLE_VM_VCPU_STATE_H */
