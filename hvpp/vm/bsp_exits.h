#ifndef SYLE_VM_BSP_EXITS_H
#define SYLE_VM_BSP_EXITS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../hv/abi/arch_state.h"
#include "../../hv/firmware_cpu_mode.h"
#include "vm_profile.h"
#include "vm_profile.h"


#ifdef __cplusplus
extern "C++" {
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
struct lei_snapshot;
struct syle_nested_ops;
struct win_cpu_identity;
struct syle_halt_io;

struct syle_bsp_exit_ops {
    /* Borrowed from the currently selected BSP. */
    struct syle_vm_profile profile;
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

struct syle_e1_trace_state {
    bool active, high_halt_reported;
    unsigned sequence, steps, count, lost, calls, entry_tpr, reported_classes;
    uint64_t interrupted_ip, interrupted_sp, handler_ip, iret_ip;
};

struct syle_e1_run_ops {
    void *ctx;
    uint64_t host_primary_caps;
    const volatile uint8_t *tpr_value;
    uint64_t *gpr;
    uint32_t *entry_status;
    uint32_t *resume;
    bool (*rd)(uint32_t, uint64_t *);
    bool (*wr)(uint32_t, uint64_t);
    size_t (*fetch)(uint64_t, uint8_t[15]);
    bool (*read_reg)(uint64_t *, unsigned, uint64_t *);
    enum lvs_result (*run_once)(void *ctx);
    void (*record_call)(void *ctx, unsigned slot, uint64_t ip, uint64_t target);
    void (*record_write)(void *ctx, unsigned idx, uint64_t ip, uint64_t value,
                         unsigned before, unsigned after);
    void (*report)(void *ctx, const char *boundary, uint64_t ip, uint64_t sp);
};

enum lvs_result syle_bsp_e1_run(struct syle_e1_trace_state *state,
                                const struct syle_e1_run_ops *ops);

struct syle_bsp_irq_identity_ops {
    void *ctx;
    bool vmptrst_bad;
    uint64_t current_vmcs, bsp_vmcs_page;
    bool host_ready, host_quarantined, host_safe;
    uint64_t host_flags;
    bool lvn_armed_rip;
    uint64_t gate_primary, expected_primary;
    bool irq_window_armed;
    uint64_t expected_secondary, expected_eptp, expected_pin, gate_entry, expected_entry;
    uint64_t efer_allowed_mask, cr4_allowed_mask;
    bool (*quiescent)(void *ctx);
    bool (*rd)(uint32_t field, uint64_t *value);
    bool (*host_events_exit)(uint64_t pin);
    bool (*cs_identity_ok)(void *ctx, uint64_t cs, uint64_t cs_ar);
};
bool syle_bsp_irq_identity(const struct syle_bsp_irq_identity_ops *ops);

struct syle_bsp_irq_snapshot_ops {
    void *ctx;
    bool resume;
    bool log_fresh_gate;
    bool (*identity)(void *ctx);
    bool (*rd)(uint32_t field, uint64_t *value);
    void (*log_gate)(void *ctx, uint64_t flags, uint64_t blocking,
                     uint64_t activity, uint64_t vector);
};
bool syle_bsp_irq_snapshot(const struct syle_bsp_irq_snapshot_ops *ops,
                           uint64_t *rflags_out, uint32_t *blocking_out,
                           uint32_t *activity_out, uint32_t *primary_out);

struct syle_bsp_dirty_admit_ops {
    void *ctx;
    bool host_safe;
    uint64_t host_flags;
    bool lvn_armed_rip;
    uint64_t expected_secondary, expected_eptp;
    bool (*quiescent)(void *ctx);
    bool (*rd)(uint32_t field, uint64_t *value);
};
bool syle_bsp_dirty_admit(const struct syle_bsp_dirty_admit_ops *ops);

struct fmm_memory;
struct fat_exit;

struct syle_bsp_mode_write_ops {
    void *ctx;
    uint64_t ram_size;
    uint64_t extra_cr4_mask;
    uint64_t allowed_extra_cr4;
    bool nested_policy;
    bool nested_enabled;
    bool nested_vmcs_root_active;
    bool (*read_gate)(void *ctx, struct fcmd_gate *gate);
    bool (*dispatch_write)(const struct cpu_control_state *base, uint64_t ram_size,
                           enum fcm_register reg, uint64_t value,
                           const struct fcmd_gate *gate, struct cpu_control_state *out);
};
bool syle_bsp_mode_write(const struct cpu_control_state *current, enum fcm_register reg,
                         uint64_t value, struct cpu_control_state *out,
                         const struct syle_bsp_mode_write_ops *ops);

struct syle_bsp_cr8_log_state {
    uint64_t reserved, active_attempt, phase, last, deadline_bus, period_bus;
    uint8_t tpr;
    bool in_service, pending, terminal;
};

struct syle_bsp_cr8_ops {
    void *ctx;
    struct firmware_memory *memory;
    uint64_t *gpr;
    bool irq_session_ready;
    bool direct_tpr_mode;
    bool direct_irq_active;
    uint8_t *priority_tpr;
    void (*diag_rip)(uint64_t rip);
    bool (*clock_sync)(void *ctx);
    bool (*irq_identity)(void *ctx);
    bool (*rd)(uint32_t field, uint64_t *value);
    bool (*select_firmware_apic)(void *ctx, bool *ready);
    size_t (*fetch_mem)(const struct fmm_memory *m, uint64_t rip, uint8_t bytes[15]);
    bool (*boot_cr_encoding)(uint64_t q, unsigned len, const uint8_t bytes[15], size_t available);
    bool (*reg_read)(uint64_t gpr[15], unsigned reg, uint64_t *value);
    bool (*reg_write)(uint64_t gpr[15], unsigned reg, uint64_t value);
    bool (*irq_write)(void *ctx, uint32_t field, uint64_t value);
    void (*on_priority)(void *ctx, const char *src, uint8_t before, uint8_t after, uint64_t rip);
    void (*sample_log)(void *ctx, struct syle_bsp_cr8_log_state *out);
    int (*firmware_cr8)(void *ctx, bool write, const struct fmm_memory *m,
                        const struct fat_exit *e, unsigned len);
};
bool syle_bsp_cr8_access(uint64_t rip, uint64_t q, unsigned len, uint64_t flags,
                         uint64_t blocking, uint64_t pending_debug, uint32_t vector,
                         const struct syle_bsp_cr8_ops *ops);

struct syle_bsp_round_nested_ops {
    void *ctx;
    bool poll_guest_devices;
    bool legacy_pic_active;
    bool interrupts_active;
    bool nested_halted;
    bool nested_halt_if;
    const bool *nmi_pending;
    bool (*clock_sync)(void *ctx);
    bool (*disk_tick)(void *ctx);
    bool (*managed_input)(void *ctx);
    bool (*poll_ps2)(void *ctx);
    bool (*poll_bus_lines)(void *ctx);
    void (*poll_pmu)(void *ctx);
    bool (*poll_lapic)(void *ctx, uint64_t *now);
    bool (*select_apic)(void *ctx, uint8_t *vec);
    void (*on_wait_irq)(void *ctx);
};
bool syle_bsp_round_prepare_nested(bool *idle, const struct syle_bsp_round_nested_ops *ops);

struct syle_bsp_round_dispatch_ops {
    void *ctx;
    uint64_t *out_reason;
    bool trace_quiet;
    bool (*clock_sync)(void *ctx);
    bool (*rd)(uint32_t field, uint64_t *value);
    void (*report_exit)(void *ctx, uint64_t reason, uint64_t rip, uint64_t q);
    bool (*dispatch_bsp)(void *ctx, uint64_t reason);
    void (*report_reject)(void *ctx, uint64_t reason, uint64_t rip, uint64_t q);
};
bool syle_bsp_round_dispatch_primary(uint64_t reason, const struct syle_bsp_round_dispatch_ops *ops);

bool syle_vcpu_debug_gate(uint32_t host_leaf1_edx, bool allow_guest_db, bool legacy_pic_active,
                          bool debug_pf_armed, struct fcmd_gate *out);
bool syle_vcpu_irq_snapshot(bool resume, bool log_fresh_gate, struct lei_snapshot *out,
                            uint32_t *primary_out);
bool syle_vcpu_cache_maintain(bool *attempted, bool armed_rip, bool (*cache_allowed_fn)(void),
                              bool (*maintain_fn)(void));

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
namespace syle::vm_runtime {
    // The caller owns the selected BSP lane until the handler returns.
    bool bsp_exit(firmware_vcpu_execution &, const firmware_exit_frame &, const syle_bsp_exit_ops &) noexcept;
    bool bsp_tsc_exit(firmware_vcpu_execution &, uint64_t, const firmware_exit_frame &,
                      const syle_bsp_exit_ops &) noexcept;
    int bsp_profile_msr(uint64_t reason, const firmware_exit_frame &frame, uint64_t gpr[15],
                        const syle_bsp_profile_msr_ops &ops) noexcept;
    lvs_result bsp_e1_run(syle_e1_trace_state &state, const syle_e1_run_ops &ops) noexcept;
    bool bsp_irq_identity(const syle_bsp_irq_identity_ops &ops) noexcept;
    bool bsp_irq_snapshot(const syle_bsp_irq_snapshot_ops &ops, uint64_t &rflags_out,
                          uint32_t &blocking_out, uint32_t &activity_out,
                          uint32_t &primary_out) noexcept;
    bool bsp_dirty_admit(const syle_bsp_dirty_admit_ops &ops) noexcept;
    bool read_debug_gate(uint32_t host_leaf1_edx, bool allow_guest_db, bool legacy_pic_active,
                         bool debug_pf_armed, fcmd_gate &out) noexcept;
    bool irq_snapshot(bool resume, bool log_fresh_gate, lei_snapshot &out, uint32_t &primary_out) noexcept;
    bool cache_maintain(bool &attempted, bool armed_rip, bool (*cache_allowed_fn)(), bool (*maintain_fn)()) noexcept;
    bool bsp_mode_write(const cpu_control_state &current, fcm_register reg, uint64_t value,
                        cpu_control_state &out, const syle_bsp_mode_write_ops &ops) noexcept;
    bool bsp_cr8_access(uint64_t rip, uint64_t q, unsigned len, uint64_t flags,
                        uint64_t blocking, uint64_t pending_debug, uint32_t vector,
                        const syle_bsp_cr8_ops &ops) noexcept;
    bool bsp_round_prepare_nested(bool &idle, const syle_bsp_round_nested_ops &ops) noexcept;
    bool bsp_round_dispatch_primary(uint64_t reason, const syle_bsp_round_dispatch_ops &ops) noexcept;
}  // namespace syle::vm_runtime
}
#endif /* __cplusplus */

#endif
