#ifndef SYLE_VMX_NESTED_GLUE_H
#define SYLE_VMX_NESTED_GLUE_H

#include <stddef.h>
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
    bool (*has_event)(unsigned);
    bool (*cr8)(unsigned, bool, uint64_t *);
    bool (*l1_irq_poll)(uint8_t *);
    bool (*l1_irq_accept)(uint8_t);
    void (*irq0_report)(void);
    bool (*ordering_barrier)(void);
    bool (*cache_maintain)(void *);
    bool (*device_access)(struct nested_l1_context *, uint64_t);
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
    void **hv_cpus;
};

/* Firmware projects profile choices and physical backing; the VMX adapter
 * validates the resulting EPT01 mapping without knowing the guest RAM layout. */
struct vmx_nested_caps_config vmx_nested_glue_caps(bool extended, bool pmu, uint64_t extra_cr4,
                                                  bool smp, uint64_t secondary, bool timer, unsigned timer_shift);
bool vmx_nested_glue_bind(struct vmx_nested_engine *, const struct vmx_nested_host_hooks *,
                          bool smp, struct syle_nested_ops *);
struct vmx_nested_ept01_page {
    void *ctx;
    uint64_t tables[4], ram;
    unsigned indices[4];
    void *(*map_page)(void *, uint64_t);
    bool (*owns_page)(void *, uint64_t);
};
bool vmx_nested_glue_ram_page(const struct vmx_nested_ept01_page *, uint64_t *, const uint64_t **, uint8_t *);
bool vmx_nested_glue_ram_address(const struct nested_l1_context *, uint64_t gpa, unsigned access,
                               bool (*ram_page)(void *, uint64_t, uint8_t, uint64_t *, const uint64_t **, uint8_t *),
                               void *, uint64_t *);

struct vmx_nested_device_state {
    uint64_t cs, ar, cs_base, cr0, cr3, cr4, efer, rip, gla, flags, block, regs[16];
};
bool vmx_nested_glue_device_state(const struct vmx_nested_glue *, struct nested_l1_context *,
                                  struct vmx_nested_device_state *);
bool vmx_nested_glue_device_retire(const struct vmx_nested_glue *, struct nested_l1_context *,
                                   const struct vmx_nested_device_state *, bool store, unsigned reg,
                                   uint64_t value, uint64_t next_rip);

enum { VMX_GLUE_TIMER_SUBMIT, VMX_GLUE_TIMER_DELIVER, VMX_GLUE_TIMER_EXPIRED };
void vmx_nested_glue_drop_cpu(const struct vmx_nested_glue *);
void vmx_nested_glue_drop_ept(const struct vmx_nested_glue *);
void vmx_nested_glue_drop_all(const struct vmx_nested_glue *, bool keep_suspended);
bool vmx_nested_glue_reset_shadow(const struct vmx_nested_glue *, struct nested_l1_context *);
bool vmx_nested_glue_reflect_host(const struct vmx_nested_glue *);
bool vmx_nested_glue_reentry_event(const struct vmx_nested_glue *, struct nested_l1_context *);
bool vmx_nested_glue_preempt_ticks(const struct vmx_nested_glue *, const struct nested_l1_context *, uint64_t *);
bool vmx_nested_glue_run_entry(const struct vmx_nested_glue *);
bool vmx_nested_glue_resume_cpu(const struct vmx_nested_glue *, unsigned id, bool *resumed);
enum syle_nested_status vmx_nested_glue_handle_insn(const struct vmx_nested_insn_io *, uint32_t, uint64_t,
                                                   uint32_t, uint64_t, uint64_t);
enum syle_nested_status vmx_nested_glue_handle_msr(const struct vmx_nested_insn_io *, uint32_t, bool, uint64_t *);
enum syle_nested_status vmx_nested_glue_enter_l2_slice(const struct vmx_nested_glue *, uint64_t *);

struct vmx_nested_register_burst_ops {
    void *ctx;
    uint64_t *gpr;
    uint32_t *entry_status;
    uint32_t *resume;
    uint64_t *vcpu_entries;
    uint64_t *ap_entries;
    bool (*events_idle)(void *);
    bool (*read_field)(void *, uint32_t, uint64_t *);
    bool (*write_field)(void *, uint32_t, uint64_t);
    bool (*read_reg)(uint64_t *, unsigned, uint64_t *);
    bool (*write_reg)(uint64_t *, unsigned, uint64_t);
    bool (*can_enter)(void *);
    bool (*enter)(void *);
};
bool vmx_nested_glue_register_burst(struct nested_l1_context *ctx,
                                    const struct vmx_nested_register_burst_ops *ops);

struct vmx_nested_device_access_ops {
    void *ctx;
    bool (*decode_validate)(void *ctx, const struct vmx_nested_device_state *state,
                            uint64_t qual, uint64_t gpa,
                            uint8_t bytes_out[15], size_t *size_out, bool *decoded_out,
                            uint64_t *linear_out, uint64_t *next_rip_out,
                            unsigned *width_out, bool *write_out,
                            unsigned *reg_out, uint64_t *store_value_out);
    void (*log_decode_fail)(void *ctx, size_t size, uint64_t opcode_le, uint64_t gla,
                            bool decoded, uint64_t decoded_linear, unsigned width);
    bool (*access_lapic)(void *ctx, unsigned off, bool write, uint32_t *value);
    bool (*access_ioapic)(void *ctx, unsigned off, bool write, uint32_t *value);
    bool (*access_hpet)(void *ctx, const struct vmx_nested_device_state *state,
                        unsigned off, unsigned width, bool write, uint64_t value64);
};
bool vmx_nested_glue_device_access(const struct vmx_nested_glue *g,
                                   struct nested_l1_context *ctx,
                                   uint64_t base,
                                   const struct vmx_nested_device_access_ops *ops);
struct vmx_nested_caps_config syle_vm_nested_build_caps(const struct syle_nested_config *cfg);
struct vmx_nested_glue syle_vm_nested_build_glue(const struct syle_nested_config *cfg);
struct vmx_nested_insn_io syle_vm_nested_build_insn_io(const struct syle_nested_config *cfg);
#ifdef __cplusplus
}
#endif
#endif
