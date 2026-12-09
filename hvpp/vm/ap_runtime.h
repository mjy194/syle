#ifndef SYLE_VM_AP_RUNTIME_H
#define SYLE_VM_AP_RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C++" {
extern "C" {
#endif

#include "../../hv/firmware_cpu_profile.h"
#include "../../hv/firmware_cpu_mode.h"
#include "run.h"
#include "vcpu/instructions.h"

    bool syle_ap_imcr_io(uint64_t g[15], uint64_t rip, uint64_t qualification, unsigned len, uint8_t *imcr_index,
                         uint8_t *imcr, void *ctx, size_t (*io_fetch)(void *ctx, uint64_t rip, uint8_t bytes[15]),
                         bool (*vmwrite)(void *ctx, uint32_t field, uint64_t value));

    void syle_ap_cpu_identity(uint32_t leaf, uint32_t sub, unsigned id, unsigned vcpu_count, bool advertise_topology,
                              struct fcp_result *r);

    bool syle_ap_clock_read_exit(uint64_t reason, void *ctx,
                                 bool (*vmread)(void *ctx, uint32_t field, uint64_t *value));

    bool syle_ap_nested_register_exit(uint64_t reason, void *ctx,
                                      bool (*vmread)(void *ctx, uint32_t field, uint64_t *value));

    struct guest_apic;
    struct vcpu_event_commit;
    bool syle_ap_lapic_poll(struct guest_apic *, uint64_t reference, uint64_t origin, uint64_t *backlog, unsigned id,
                            uint64_t *now, void (*trace)(unsigned, const struct guest_apic *, uint64_t, uint64_t));
    bool syle_ap_lapic_stage(struct guest_apic *, struct vcpu_event_commit *, unsigned id, unsigned *injected,
                             bool (*rd)(uint32_t, uint64_t *), bool (*wr)(void *, uint32_t, uint64_t),
                             void (*blocked)(unsigned, bool, uint64_t, uint64_t));
    bool syle_ap_lapic_access(struct guest_apic *, unsigned id, uint32_t off, bool write, uint32_t *value, uint64_t now,
                              unsigned *svr_changes, uint64_t *backlog, volatile uint8_t *tpr_shadow,
                              bool (*eoi)(unsigned));
    bool syle_ap_route_ipi(unsigned count, unsigned sender, uint32_t high, uint32_t command, bool allow_nmi,
                           struct guest_apic *(*lookup)(unsigned),
                           void (*delivered)(unsigned sender, unsigned target, unsigned vector, bool nmi, bool fresh));
    bool syle_ap_route_vm_ipi(struct syle_vm_handle, unsigned count, unsigned sender, uint32_t high, uint32_t command, bool allow_nmi,
                               struct guest_apic *(*lookup)(unsigned),
                               void (*delivered)(unsigned, unsigned, unsigned, bool, bool));

    struct firmware_ap_cpu;
    struct syle_ap_start_ops {
            void *ctx;
            unsigned count;
            unsigned *selected;
            uint64_t bsp_page;
            struct firmware_ap_cpu *aps;  /* count - 1 resident AP records, indexed by id - 1. */
            bool (*switch_page)(void *, uint64_t, uint64_t);
            bool (*write)(void *, uint32_t, uint64_t);
            bool (*reset)(void *, unsigned);
            void (*restore_failed)(void *);
    };

    /* Consume a BSP INIT/SIPI startup command. Never leave an AP selected. */
    bool syle_ap_start(const struct syle_ap_start_ops *, uint32_t high, uint32_t command);

    struct ft100_mmio;
    struct syle_ap_reset {
            void *ctx;
            struct firmware_ap_cpu *ap;
            const uint64_t *reset_gpr;
            uint64_t *backlog;
            uint8_t *pending_ipi;  /* Optional, 256 elements. */
            uint64_t bsp_page, epoch, reference, max_gap, exception_bitmap;
            bool handoff, debug_pf, vmx_tsc_policy, runtime_smp;
            bool (*switch_page)(void *, uint64_t, uint64_t);
            bool (*read)(void *, uint32_t, uint64_t *);
            bool (*write)(void *, uint32_t, uint64_t);
            bool (*program_reset)(void *);
            bool (*mode_commit)(struct cpu_control_state *, const struct cpu_control_state *);
            bool (*bind_irq)(void *);
            void (*restore_failed)(void *);
    };
    bool syle_ap_reset_cpu(const struct syle_ap_reset *);

    bool syle_ap_run_burst(struct syle_vm_handle, struct firmware_ap_cpu *, const bool *handoff, unsigned cpu_count,
                           uint64_t *reference, uint64_t *scaled_slots, bool windows_policy, bool runtime_smp,
                           bool collected, unsigned vector);

    struct vmx_nested_glue;
    bool syle_ap_step_native(unsigned id, const struct vmx_nested_glue *);
    bool syle_ap_group_native(unsigned count, uint64_t low, uint64_t high, enum lvs_result *bsp);

    enum syle_ap_exit_check { SYLE_AP_EXIT_VALID, SYLE_AP_EXIT_SNAPSHOT, SYLE_AP_EXIT_QUALIFICATION };
    enum syle_ap_exit_check syle_ap_check_exit(const struct vm_exit_info *, unsigned id, uint64_t page,
                                               struct vm_exit_receipt *receipt);

    struct syle_ap_collect_ops {
            bool (*safe)(void);
            void (*fatal)(void);
            bool (*failure)(const char *, bool current_exit);
            bool debug_pf;
            bool (*write_field)(void *, uint32_t, uint64_t);
            bool (*lapic_accepted)(unsigned, unsigned);
            bool (*sync_paging)(struct cpu_control_state *);
            bool windows_policy;
    };
    bool syle_ap_collect_exit(struct firmware_ap_cpu *, unsigned id, enum lvs_result, unsigned vector,
                              const struct syle_ap_collect_ops *);
    bool syle_ap_collect_exit_native(struct firmware_ap_cpu *, unsigned id, enum lvs_result, unsigned vector,
                                     bool debug_pf, bool windows_policy);

    struct syle_ap_cpu_exit {
            struct cpu_control_state *mode;
            uint64_t *gpr;
            uint64_t rip;
            uint64_t *last_operand;
            uint8_t *tpr;
            bool *halt_if, *runnable;
            bool windows_policy, handoff;
            bool (*read)(uint32_t, uint64_t *);
            bool (*write)(uint32_t, uint64_t);
            bool (*mode_write)(const struct cpu_control_state *, enum fcm_register, uint64_t,
                               struct cpu_control_state *);
            bool (*mode_commit)(struct cpu_control_state *, const struct cpu_control_state *);
    };

    struct syle_ap_cpu_exit syle_ap_cpu_exit_view(
        struct firmware_ap_cpu *, bool windows_policy, bool handoff,
        bool (*read)(uint32_t, uint64_t *), bool (*write)(uint32_t, uint64_t),
        bool (*mode_write)(const struct cpu_control_state *, enum fcm_register, uint64_t, struct cpu_control_state *),
        bool (*mode_commit)(struct cpu_control_state *, const struct cpu_control_state *));

    bool syle_ap_cr_exit(const struct syle_ap_cpu_exit *, uint64_t len, uint64_t qualification);
    bool syle_ap_halt_exit(const struct syle_ap_cpu_exit *, uint64_t len);

    struct firmware_memory;
    struct fmm_memory;
    struct fat_exit;
    struct guest_mmio_mov;
    struct ft100_mmio;

    struct syle_bus_ap_mmio;
    struct syle_ap_mmio {
            struct firmware_memory *memory;
            struct ft100_mmio *timer;
            struct guest_apic *lapic;
            uint64_t *gpr;
            uint64_t rip, qualification, epoch, reference;
            uint64_t *operand;
            uint32_t *value;
            unsigned id;
            bool advanced_ept, handoff;
            bool (*read)(uint32_t, uint64_t *);
            bool (*write)(uint32_t, uint64_t);
            /* Returns -1 for an unclaimed target, 0 for error, 1 for committed. */
            const struct syle_bus_ap_mmio *device;
            bool (*decode)(const struct fmm_memory *, const struct fat_exit *, const uint64_t *,
                           struct guest_mmio_mov *);
            struct syle_vm_handle vm;
            unsigned cpu_count;
            bool allow_nmi;
            struct guest_apic *(*lookup)(unsigned);
            void (*delivered)(unsigned, unsigned, unsigned, bool, bool);
            uint64_t origin, *backlog;
            unsigned *svr_changes;
            volatile uint8_t *tpr_shadow;
            bool (*eoi)(unsigned);
            void (*timer_trace)(unsigned, const struct guest_apic *, uint64_t, uint64_t);
    };

    struct syle_ap_pause_ops {
            struct firmware_memory *memory;
            uint64_t reference;
            unsigned cpu_count;
            bool handoff;
            bool (*read)(void *, uint32_t, uint64_t *);
            bool (*write)(void *, uint32_t, uint64_t);
            bool runtime_smp;
            bool native_irq_policy;
    };
    bool syle_ap_pause_exit(struct firmware_ap_cpu *, uint64_t len, const struct syle_ap_pause_ops *);

    bool syle_ap_mmio_exit(const struct syle_ap_mmio *);

    bool syle_ap_failure_report(struct firmware_ap_cpu *ap, unsigned cpu_id, const char *step, bool current_exit,
                                bool (*read_field)(uint32_t, uint64_t *));

    bool syle_ap_rdpmc_exit(struct firmware_ap_cpu *ap, uint64_t len,
                            bool (*read_field)(uint32_t, uint64_t *),
                            bool (*write_ctx)(void *, uint32_t, uint64_t),
                            void *gp_ctx, bool (*inject_gp)(void *));

    struct syle_ap_cache_ops {
            struct firmware_memory *memory;
            bool cache_allowed;
            size_t (*fetch)(uint64_t, uint8_t[15]);
            bool (*read_field)(uint32_t, uint64_t *);
            bool (*read_ctx)(void *, uint32_t, uint64_t *);
            bool (*write_ctx)(void *, uint32_t, uint64_t);
            bool (*sample)(void *);
            bool (*maintain)(void *);
    };
    bool syle_ap_cache_exit(struct firmware_ap_cpu *ap, uint64_t len, uint64_t qualification,
                            const struct syle_ap_cache_ops *ops);

    struct syle_ap_debug_ops {
            size_t (*fetch)(uint64_t, uint8_t[15]);
            bool (*gate_ok)(void);
            bool (*read_field)(uint32_t, uint64_t *);
            bool (*write_ctx)(void *, uint32_t, uint64_t);
    };
    bool syle_ap_debug_exit(struct firmware_ap_cpu *ap, uint64_t len, uint64_t qualification,
                            const struct syle_ap_debug_ops *ops);

    struct syle_ap_tsc_update_cfg {
            bool handoff;
            unsigned cpu_count;
            bool tsc_uncertain_ok;
            bool parallel_invlpg_opt;
            uint64_t primary_caps;
            uint64_t secondary_caps;
            uint64_t vmx_multiplier;
            uint64_t vmx_offset;
            uint64_t tsc_origin;
            uint32_t verified_sequence;
            bool verified_sequence_valid;
            bool (*read_field)(uint32_t, uint64_t *);
            bool (*write_field)(uint32_t, uint64_t);
    };
    bool syle_ap_tsc_update(struct firmware_ap_cpu *ap, const struct syle_ap_tsc_update_cfg *cfg);

    struct fmm_memory;
    struct fat_exit;
    struct guest_mmio_mov;

    struct syle_ap_bsp_lapic_mmio_ops {
            void *ctx;
            uint64_t *gpr;
            bool *handoff;
            bool (*decode_mov)(const struct fmm_memory *m, const struct fat_exit *e,
                               const uint64_t gpr[15], struct guest_mmio_mov *mov);
            bool (*fiap_mmio_read)(void *ctx, const struct fmm_memory *m, const struct fat_exit *e);
            bool (*prepare_handoff)(void *ctx);
            bool (*lapic_reg)(void *ctx, unsigned id, uint32_t off, bool write, uint32_t *value);
            bool (*reg_write)(void *ctx, unsigned reg, uint64_t value);
            bool (*wr)(uint32_t field, uint64_t value);
    };
    bool syle_ap_bsp_lapic_mmio(const struct fmm_memory *m, const struct fat_exit *e,
                                const struct syle_ap_bsp_lapic_mmio_ops *ops);

    struct syle_ap_bsp_icr_mmio_ops {
            void *ctx;
            uint64_t *gpr;
            bool handoff;
            uint32_t *icr_high;
            uint32_t *icr_low;
            const struct syle_ap_start_ops *start_ops;
            bool (*decode_mov)(const struct fmm_memory *m, const struct fat_exit *e,
                               const uint64_t gpr[15], struct guest_mmio_mov *mov);
            bool (*send_ipi)(void *ctx, unsigned sender, uint32_t high, uint32_t low);
            bool (*wr)(uint32_t field, uint64_t value);
    };
    bool syle_ap_bsp_icr_mmio(const struct fmm_memory *m, const struct fat_exit *e,
                              const struct syle_ap_bsp_icr_mmio_ops *ops);

    struct syle_ap_publish_lane_ops {
            void *ctx;
            unsigned *selected_ap;
            uint64_t bsp_page;
            uint64_t ap_page;
            unsigned cpu_count;
            bool nested_enabled;
            const bool *ap_runnable;
            const uint64_t *ap_last_reason;
            const uint64_t *ap_last_operand;
            bool (*switch_page)(void *ctx, uint64_t from, uint64_t to);
            bool (*dispatch_entry)(void *ctx);
            bool (*is_nested_register_exit)(uint64_t reason);
            bool (*is_clock_read_exit)(uint64_t reason);
            bool (*tsc_update)(void *ctx);
            bool (*prepare_entry)(void *ctx, unsigned *vector);
            enum lvs_result (*run_ap)(void *ctx);
            bool (*collect_exit)(void *ctx, enum lvs_result run, unsigned vector);
            bool (*rd)(uint32_t field, uint64_t *value);
            void (*fatal)(void *ctx);
    };
    bool syle_ap_publish_lane_run(unsigned id, const struct syle_ap_publish_lane_ops *ops);

    struct syle_ap_prepare_entry_ops {
            void *ctx;
            bool handoff;
            bool extended_entry;
            bool ia32e;
            bool irq_active;
            bool check_host_tsc_uncertainty;
            bool host_tsc_uncertain_ok;
            bool native_pause;
            bool runtime_smp;
            unsigned cpu_count;
            unsigned timer_shift;
            bool (*prepare_event)(void *ctx, unsigned *vector);
            bool (*enable_paging)(void *ctx);
            bool (*update_tsc)(void *ctx, bool eligible);
            bool (*wr)(uint32_t field, uint64_t value);
            bool (*report_failure)(void *ctx, const char *step, bool current_exit);
    };
    bool syle_ap_prepare_entry_run(unsigned *vector, const struct syle_ap_prepare_entry_ops *ops);

    struct syle_ap_cpuid_ops {
            void *ctx;
            unsigned cpu_id;
            unsigned vcpu_count;
            bool advertise_topology;
            bool nested_enabled;
            bool extended_identity;
            bool pmu_available;
            uint32_t pmu_cpuid_eax;
            uint32_t pmu_cpuid_ebx;
            bool (*query_base)(void *ctx, uint32_t leaf, uint32_t sub, struct fcp_result *r);
            bool (*l1_latency_override)(void *ctx, unsigned id, uint32_t leaf, uint32_t sub, struct fcp_result *r);
            void (*apply_identity)(void *ctx, uint32_t leaf, struct fcp_result *r);
            void (*apply_xstate)(void *ctx, uint32_t leaf, uint32_t sub, struct fcp_result *r);
    };
    bool syle_ap_cpuid_query(uint32_t leaf, uint32_t sub, struct cpu_cpuid_result *out,
                             const struct syle_ap_cpuid_ops *ops);

    struct syle_ap_msr_model_ops {
            void *ctx;
            enum cpu_msr_model_result (*pmu_msr)(void *ctx, uint32_t msr, bool write, uint64_t *operand);
            enum cpu_msr_model_result (*model_msr)(void *ctx, uint32_t msr, bool write, uint64_t *operand);
            bool (*pat_types_valid)(uint64_t value);
            bool (*rd)(uint32_t field, uint64_t *value);
            bool (*wr)(uint32_t field, uint64_t value);
    };
    enum cpu_msr_model_result syle_ap_msr_model_access(uint32_t msr, bool write, uint64_t *operand,
                                                       const struct syle_ap_msr_model_ops *ops);

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
namespace syle::vm_runtime {

bool ap_imcr_io(uint64_t g[15], uint64_t rip, uint64_t qualification, unsigned len, uint8_t &imcr_index, uint8_t &imcr,
                void *ctx, size_t (*io_fetch)(void *ctx, uint64_t rip, uint8_t bytes[15]),
                bool (*vmwrite)(void *ctx, uint32_t field, uint64_t value)) noexcept;

void ap_cpu_identity(uint32_t leaf, uint32_t sub, unsigned id, unsigned vcpu_count, bool advertise_topology,
                     fcp_result &r) noexcept;

bool ap_clock_read_exit(uint64_t reason, void *ctx,
                        bool (*vmread)(void *ctx, uint32_t field, uint64_t *value)) noexcept;

bool ap_nested_register_exit(uint64_t reason, void *ctx,
                             bool (*vmread)(void *ctx, uint32_t field, uint64_t *value)) noexcept;

bool ap_bsp_lapic_mmio(const fmm_memory &m, const fat_exit &e,
                       const syle_ap_bsp_lapic_mmio_ops &ops) noexcept;

bool ap_bsp_icr_mmio(const fmm_memory &m, const fat_exit &e,
                     const syle_ap_bsp_icr_mmio_ops &ops) noexcept;

bool ap_publish_lane_run(unsigned id, const syle_ap_publish_lane_ops &ops) noexcept;

bool ap_prepare_entry_run(unsigned &vector, const syle_ap_prepare_entry_ops &ops) noexcept;
bool ap_cpuid_query(uint32_t leaf, uint32_t sub, cpu_cpuid_result &out,
                    const syle_ap_cpuid_ops &ops) noexcept;
cpu_msr_model_result ap_msr_model_access(uint32_t msr, bool write, uint64_t &operand,
                                         const syle_ap_msr_model_ops &ops) noexcept;

}  // namespace syle::vm_runtime
}
#endif /* __cplusplus */

#endif /* SYLE_VM_AP_RUNTIME_H */
