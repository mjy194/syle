#ifndef SYLE_HV_VMX_NESTED_TYPES_H
#define SYLE_HV_VMX_NESTED_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Self-contained nested VMX contracts and minimal architectural types
 * (self-contained internal nested contracts). */

#define LVS_MSR_COUNT 6u
#define GPM_COUNTERS 2u
#define GPM_MASK ((UINT64_C(1) << 40) - 1)
#define GPM_GLOBAL_MASK ((UINT64_C(1) << GPM_COUNTERS) - 1)

enum lvs_result {
    LVS_BAD_STATE,
    LVS_CAPTURE_FAILED,
    LVS_ENTRY_FAILED,
    LVS_GUEST_CAPTURE_FAILED,
    LVS_HOST_DIRTY,
    LVS_EXIT
};

struct cpu_control_state {
    uint64_t cr0, cr3, cr4, efer;
    bool ia32e;
};

struct lvs_ops {
    void *ctx;
    bool (*save_fx)(void *, uint8_t *);
    bool (*load_fx)(void *, const uint8_t *);
    bool (*read_msr)(void *, uint32_t, uint64_t *);
    bool (*write_msr)(void *, uint32_t, uint64_t);
    bool (*enter)(void *);
};

struct lvs_image {
#ifdef __cplusplus
    alignas(64) uint8_t fx[576];
#else
    _Alignas(64) uint8_t fx[576];
#endif
    uint64_t msr[LVS_MSR_COUNT];
};

struct lvs_state {
    struct lvs_image host, guest;
    struct lvs_ops owner;
    bool ready, host_dirty, guest_valid;
    void *execution;
};

struct fwb_state {
    bool failed, busy;
};

struct fbd_bank {
    uint64_t address[4];
    bool failed, busy;
    bool single_step;
};

struct guest_pmu {
    uint64_t counter[GPM_COUNTERS];
    uint32_t select[GPM_COUNTERS];
    uint32_t global;
    uint32_t status;
    bool pmi;
};

static inline bool gpm_valid_global(uint64_t value) {
    return !(value & ~(uint64_t)GPM_GLOBAL_MASK);
}

struct lvn_context {
    uint64_t gpr[15];
    uint32_t resume;
    uint32_t entry_status;
    struct guest_pmu pmu;
    bool pmu_available;
    uint32_t extra_cr4;
};

enum syle_nested_status {
    SYLE_NESTED_NOT_HANDLED = 0,
    SYLE_NESTED_CONTINUE,
    SYLE_NESTED_YIELD,
    SYLE_NESTED_FAULT
};

enum {
    SYLE_NESTED_TIMER_SUBMIT = 0,
    SYLE_NESTED_TIMER_DELIVER = 1,
    SYLE_NESTED_TIMER_EXPIRED = 2
};

struct syle_nested_ops {
    void *ctx;
    bool (*is_msr_supported)(void *ctx, uint32_t msr);
    enum syle_nested_status (*handle_insn)(void *ctx, uint32_t cpu_id, uint32_t reason, uint64_t rip,
                                           uint32_t insn_len, uint64_t qualification, uint64_t rflags);
    enum syle_nested_status (*handle_msr)(void *ctx, uint32_t cpu_id, uint32_t msr, bool write,
                                          uint64_t *value);
    enum syle_nested_status (*enter_l2_slice)(void *ctx, uint32_t cpu_id, uint64_t budget, uint64_t *consumed);
    bool (*quiesce)(void *ctx);
    bool (*release)(void *ctx);
};

struct nested_l1_context;
struct vmx_nested_engine;
struct vmx_nested_glue;
struct vmx_nested_glue_io;
struct vmx_nested_rdtsc_result;
struct lvp_plan;

struct syle_nested_config {
    const struct vmx_nested_glue_io *glue_io;
    struct nested_l1_context *cpus;
    struct nested_l1_context **current;
    const struct lvp_plan *plan;
    const uint64_t *reference;
    uint64_t tsc_origin;
    uint64_t vmxon_page;
    uint64_t host_vmcs;
    uint64_t vmx_basic;
    uint64_t primary_caps;
    uint64_t secondary_caps;
    uint64_t extra_cr4_mask;
    uint64_t extra_cr4;
    unsigned cpu_count;
    unsigned physical_bits;
    unsigned timer_shift;
    unsigned cap_timer_shift;
    bool enabled;
    bool smp;
    bool extended_caps;
    bool pmu_available;
    bool shadow_large;
    bool virtual_vpid;
    bool switched_pmu;
    bool ordering_cache;
    bool virtual_timer;
    bool yield_on_pause;
    bool l1_pic_active;

    void *insn_ctx;
    bool (*vmcs_read)(void *, uint32_t, uint64_t *);
    bool (*vmcs_write)(void *, uint32_t, uint64_t);
    bool (*gpr_read)(void *, unsigned, uint64_t *);
    bool (*gpr_write)(void *, unsigned, uint64_t);
    bool (*cs_identity)(void *, uint64_t, uint64_t);
    size_t (*fetch_insn)(void *, uint64_t, uint8_t[15]);
    bool (*translate_gva)(void *, uint64_t, bool, uint64_t *);
    bool (*ram_range)(void *, uint64_t, size_t);
    bool (*read_ram)(void *, uint64_t, void *, size_t);
    bool (*write_ram)(void *, uint64_t, const void *, size_t);
    void **hv_cpus;
};

struct syle_nested_binding {
    void *cb_ctx;
    struct syle_nested_config (*snapshot)(void *);
};

bool syle_nested_other_cpu_owns_region(const struct nested_l1_context *cpus, unsigned cpu_count,
                                       const struct nested_l1_context *current, uint64_t page);
bool syle_nested_reset_shadow_all(const struct syle_nested_config *cfg);
void syle_nested_drop_all(const struct syle_nested_config *cfg, bool keep_suspended);
bool syle_nested_reentry_event(const struct syle_nested_config *cfg, struct nested_l1_context *ctx);
enum syle_nested_status syle_nested_handle_insn(const struct syle_nested_config *cfg, uint32_t reason,
                                                uint64_t rip, uint32_t insn_len, uint64_t qualification,
                                                uint64_t rflags);
enum syle_nested_status syle_nested_handle_msr(const struct syle_nested_config *cfg, uint32_t msr, bool write,
                                               uint64_t *value);
enum syle_nested_status syle_nested_enter_l2_slice(const struct syle_nested_config *cfg, uint64_t *consumed);
bool syle_nested_bind_ops(struct vmx_nested_engine *engine, struct syle_nested_binding *binding, bool smp,
                          struct syle_nested_ops *ops);
bool syle_nested_rdtsc_fields(const struct vmx_nested_rdtsc_result *res, uint64_t *cs,
                              uint64_t *sample_tsc, uint64_t *offset, uint64_t *value);

#ifdef SYLE_NESTED_VMX
#ifdef __cplusplus
extern struct nested_l1_context syle_nested_l1_bank[];
extern struct vmx_nested_engine syle_nested_engine_storage;
#endif

bool vmx_nested_glue_resume_cpu(const struct vmx_nested_glue *, unsigned id, bool *resumed);
uint64_t syle_nested_context_page(const struct nested_l1_context *ctx);
unsigned syle_nested_context_index(const struct nested_l1_context *base,
                                   const struct nested_l1_context *cur);
bool syle_nested_context_take_pause_backoff(struct nested_l1_context *base, unsigned id);
bool syle_nested_context_is_suspended(const struct nested_l1_context *base, unsigned id);
#endif

#ifdef __cplusplus
}
#endif

#endif /* SYLE_HV_VMX_NESTED_TYPES_H */
