#ifndef SYLE_VM_BSP_EXITS_H
#define SYLE_VM_BSP_EXITS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* An admitted VMCS snapshot, borrowed for one synchronous exit. */
struct firmware_exit_frame {
    uint64_t rip, len, q, vector, cs, flags, blocking, pending_debug, user_ar, reason;
};

static inline bool syle_bsp_instruction_state(uint64_t reason, const struct firmware_exit_frame *f) {
    return !(f->flags & (UINT64_C(1) << 8)) && (!(f->flags & (UINT64_C(1) << 16)) || reason == 48) &&
           (!f->blocking || (reason == 16 && f->blocking == 1 && (f->flags & 0x200))) && !f->pending_debug;
}

struct fcp_result;
struct firmware_vcpu_execution;
struct firmware_memory;
struct ftsc_state;
struct fcmd_gate;
struct syle_nested_ops;
struct win_cpu_identity;
struct syle_halt_io;

struct syle_bsp_exit_ops {
    /* Borrowed from the currently selected BSP. */
    struct firmware_memory *memory;
    struct ftsc_state *tsc;
    const struct syle_nested_ops *nested;
    const struct win_cpu_identity *identity;
    const struct syle_halt_io *halt_io;
    bool *bsp_halted;
    uint64_t domain, ept_caps;
    uint32_t clock_cpu;
    unsigned cpu_count;
    bool scaled_tsc, handoff, trace_quiet;
    bool (*read)(uint32_t, uint64_t *);
    bool (*pause_read)(void *, uint32_t, uint64_t *);
    bool (*write)(uint32_t, uint64_t);
    bool (*irq_write)(void *, uint32_t, uint64_t);
    size_t (*fetch)(uint64_t, uint8_t[15]);
    bool (*query_cpuid)(uint32_t, uint32_t, struct fcp_result *);
    bool (*trace_cpuid)(uint32_t, uint32_t, struct fcp_result *);
    bool (*clock_sync)(void);
    bool (*irq_identity)(void);
    bool (*quiescent_gate)(void);
    bool (*tsc_ready)(void);
    bool (*debug_gate)(struct fcmd_gate *);
    bool (*invlpg)(const uint64_t[15], uint64_t, uint64_t, unsigned, bool);
    bool inject_gp;
    bool (*commit_failed)(void);
    void (*trace_text)(const char *);
    void (*trace_hex)(uint64_t);
    void (*observe_halt)(uint64_t, uint64_t);
};

bool syle_bsp_exit(struct firmware_vcpu_execution *, const struct firmware_exit_frame *,
                   const struct syle_bsp_exit_ops *);
bool syle_bsp_tsc_exit(struct firmware_vcpu_execution *, uint64_t reason, const struct firmware_exit_frame *,
                       const struct syle_bsp_exit_ops *);

struct fwb_state;
struct syle_bsp_wbinvd_ops {
    bool direct_fast_path;
    bool cache_allowed;
    uint64_t host_secondary_caps;
    bool (*read_field)(uint32_t, uint64_t *);
    bool (*read_ctx)(void *, uint32_t, uint64_t *);
    bool (*write_ctx)(void *, uint32_t, uint64_t);
    void (*diag_rip)(uint64_t);
    size_t (*fetch)(uint64_t, uint8_t[15]);
    bool (*sample)(void *);
    bool (*maintain)(void *);
};
bool syle_bsp_wbinvd_exit(struct fwb_state *cache, bool *cache_attempted,
                          const struct firmware_exit_frame *frame,
                          const struct syle_bsp_wbinvd_ops *ops);

struct syle_bsp_profile_msr_ops {
    void *ctx;
    int (*pmu_msr)(void *ctx, uint32_t id, bool write, uint64_t *value);
    bool (*pat_types_valid)(uint64_t value);
    int (*model_msr)(void *ctx, uint32_t id, bool write, uint64_t *value, bool *mtrr_dirty);
    bool (*refresh_mtrr_types)(void *ctx);
    bool (*rd)(uint32_t field, uint64_t *value);
    bool (*wr)(uint32_t field, uint64_t value);
    bool (*inject_gp)(void *ctx, uint64_t flags);
};
int syle_bsp_profile_msr(uint64_t reason, const struct firmware_exit_frame *frame,
                         uint64_t gpr[15], const struct syle_bsp_profile_msr_ops *ops);

#ifdef __cplusplus
}
#endif
#endif
