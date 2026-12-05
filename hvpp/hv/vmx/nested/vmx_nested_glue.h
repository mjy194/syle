#ifndef SYLE_VMX_NESTED_GLUE_H
#define SYLE_VMX_NESTED_GLUE_H

#include "vmx_nested_insn.h"
#include "vmx_nested_vmcs_state.h"
#include "vmx_nested_shadow_ept.h"

#ifdef __cplusplus
extern "C" {
#endif

struct lvp_plan;
struct vmx_nested_rdtsc_result;

/* Platform operations are synchronous. Firmware serializes VMCS ownership and
 * provides stable state for the duration of each call. Sparse-EPT callbacks
 * retain their original per-CPU budget context, not this borrowed view. */
struct vmx_nested_glue_io {
    bool (*rd)(uint32_t, uint64_t *);
    bool (*wr)(uint32_t, uint64_t);
    bool (*batch)(struct nested_vmcs_batch *, bool);
    void (*cr_mismatch)(void *, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
    uint64_t (*alloc_page)(void *);
    void *(*map_page)(void *, uint64_t);
    bool (*writeback_page)(void *, uint64_t);
    bool (*release_page)(void *, uint64_t);
    bool (*owns_page)(uint64_t);
    bool (*clear_vmcs)(uint64_t);
    bool (*switch_vmcs)(uint64_t, uint64_t);
    bool (*can_enter)(void);
    bool (*host_safe)(void);
    void (*fatal)(void);
    enum lvs_result (*enter)(struct nested_l1_context *, bool);
    bool (*rdtsc_sample)(void *, uint64_t *);
    bool (*clock_sample)(void *, uint64_t *);
    uint32_t (*tsc_parameters)(uint64_t *, uint64_t *);
    bool (*sequence_valid)(uint32_t);
    void (*clock_trace)(struct nested_l1_context *, const struct vmx_nested_rdtsc_result *);
    void (*timer_trace)(struct nested_l1_context *, unsigned);
    bool (*read_reg)(uint64_t *, unsigned, uint64_t *);
    bool (*write_reg)(uint64_t *, unsigned, uint64_t);
    bool (*debug_apply)(struct nested_l1_context *, uint64_t *, uint64_t, uint64_t, uint64_t, uint64_t);
    void (*debug_entry)(struct nested_l1_context *);
    void (*debug_exit)(struct nested_l1_context *);
    bool (*pmu_rdpmc)(struct nested_l1_context *, unsigned, uint64_t *);
    bool (*pat_valid)(uint64_t);
    bool (*msr_list)(unsigned, uint64_t *, uint64_t *);
    bool (*irq_active)(void);
    int (*l2_interrupt)(unsigned, uint32_t, uint64_t, uint64_t, uint64_t *, bool *, bool *);
    bool (*l2_stage)(unsigned, uint64_t);
    bool (*sync_irq_window)(struct nested_l1_context *, uint64_t, bool);
    bool (*has_event)(unsigned);
    bool (*cr8)(unsigned, bool, uint64_t *);
    bool (*l1_irq_poll)(uint8_t *);
    bool (*l1_irq_accept)(uint8_t);
    void (*irq0_report)(void);
    bool (*ordering_barrier)(void);
    bool (*cache_maintain)(bool *);
    bool (*device_access)(struct nested_l1_context *, uint64_t);
    void (*verbose)(void);
    struct vmx_nested_shadow_ept_io (*shadow_io)(struct nested_l1_context *);
    bool (*ram_page)(void *, uint64_t, uint8_t, uint64_t *, const uint64_t **, uint8_t *);
    struct nested_sparse_ops sparse;
};

struct vmx_nested_glue {
    const struct vmx_nested_glue_io *io;
    struct nested_l1_context *cpus;
    struct nested_l1_context **current;
    const struct lvp_plan *plan;
    const uint64_t *reference;
    uint64_t tsc_origin, vmxon_page, host_vmcs, vmx_basic, primary_caps, secondary_caps, extra_cr4_mask;
    unsigned cpu_count, physical_bits, timer_shift;
    bool enabled, smp, shadow_large, virtual_vpid, switched_pmu, ordering_cache;
    bool virtual_timer, yield_on_pause;
};

enum { VMX_GLUE_TIMER_SUBMIT, VMX_GLUE_TIMER_DELIVER, VMX_GLUE_TIMER_EXPIRED };
void vmx_nested_glue_drop_cpu(const struct vmx_nested_glue *);
void vmx_nested_glue_drop_ept(const struct vmx_nested_glue *);
void vmx_nested_glue_drop_all(const struct vmx_nested_glue *, bool keep_suspended);
bool vmx_nested_glue_reset_shadow(const struct vmx_nested_glue *, struct nested_l1_context *);
bool vmx_nested_glue_reflect_host(const struct vmx_nested_glue *);
bool vmx_nested_glue_reentry_event(const struct vmx_nested_glue *, struct nested_l1_context *);
bool vmx_nested_glue_preempt_ticks(const struct vmx_nested_glue *, const struct nested_l1_context *, uint64_t *);
bool vmx_nested_glue_run_entry(const struct vmx_nested_glue *);
bool vmx_nested_glue_resume_slice(const struct vmx_nested_glue *);
enum syle_nested_status vmx_nested_glue_handle_insn(const struct vmx_nested_insn_io *, uint32_t, uint64_t,
                                                   uint32_t, uint64_t, uint64_t);
enum syle_nested_status vmx_nested_glue_handle_msr(const struct vmx_nested_insn_io *, uint32_t, bool, uint64_t *);
enum syle_nested_status vmx_nested_glue_enter_l2_slice(const struct vmx_nested_glue *, uint64_t *);
#ifdef __cplusplus
}
#endif
#endif
