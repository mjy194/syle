#ifndef SYLE_VM_AP_RUNTIME_H
#define SYLE_VM_AP_RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include "../../hv/firmware_cpu_profile.h"
#include "../../hv/firmware_cpu_mode.h"
#include "run.h"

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

    enum syle_ap_continue_action {
        SYLE_AP_UPDATE_TSC,
        SYLE_AP_COLLECT,
        SYLE_AP_DISPATCH,
        SYLE_AP_READ_STATE,
        SYLE_AP_NESTED_REGISTER,
        SYLE_AP_READ_CLOCK,
        SYLE_AP_SAMPLE_CLOCK,
        SYLE_AP_PREPARE_ENTRY,
        SYLE_AP_REPORT_FAILURE
    };

    struct syle_ap_continue_state {
            uint64_t reason, operand, reference;
            unsigned tpr, vcpu_count, vector;
            bool handoff, runnable, stop, nested, scaled;
            const char *failure;
            bool current_exit;
    };

    struct syle_ap_continue_ops {
            void *ctx;
            uint64_t *reference;
            bool windows_policy, runtime_smp;
            bool (*call)(void *, enum syle_ap_continue_action, struct syle_ap_continue_state *);
    };

    bool syle_ap_dispatch_burst(struct syle_vm_handle, const struct syle_ap_continue_ops *, bool collected,
                                unsigned vector);

    struct syle_ap_burst_runtime {
            struct firmware_ap_cpu *ap;
            const bool *handoff;
            unsigned cpu_count;
            uint64_t *reference;
            uint64_t *scaled_ap_slots;
            bool windows_policy, runtime_smp;
            bool (*update_tsc)(void);
            bool (*collect)(unsigned vector);
            bool (*dispatch)(void);
            bool (*stopping)(void);
            bool (*nested)(void);
            bool (*nested_register)(uint64_t reason);
            bool (*clock_read)(uint64_t reason);
            bool (*sample_clock)(uint64_t *);
            bool (*prepare)(unsigned *vector);
            bool (*failure)(const char *, bool current_exit);
    };
    bool syle_ap_run_burst(struct syle_vm_handle, const struct syle_ap_burst_runtime *, bool collected, unsigned vector);

    enum syle_ap_entry_operation {
        SYLE_AP_SYNC_CLOCK,
        SYLE_AP_SAMPLE_TIMER,
        SYLE_AP_SWITCH_IN,
        SYLE_AP_SWITCH_OUT,
        SYLE_AP_TRACE_ENTER,
        SYLE_AP_TRACE_LEAVE,
        SYLE_AP_PRIME,
        SYLE_AP_SETTLE,
        SYLE_AP_DRAIN,
        SYLE_AP_RUN_GROUP,
        SYLE_AP_GROUP_TRACE,
        SYLE_AP_FAIL_ENTRY
    };

    struct syle_ap_entry_state {
            unsigned id, vector;
            uint64_t low_mask, high_mask;
            enum lvs_result *bsp_outcome;
            const unsigned *vectors;
            const char *failure;
            bool nested, collected;
    };

    struct vmx_nested_glue;
    struct syle_ap_entry_ops {
            void *ctx;
            bool (*call)(void *, enum syle_ap_entry_operation, struct syle_ap_entry_state *);
            const struct vmx_nested_glue *nested;
    };

    bool syle_ap_step(unsigned id, const struct syle_ap_entry_ops *);
    bool syle_ap_group(unsigned count, uint64_t low_mask, uint64_t high_mask, enum lvs_result *bsp_outcome,
                       const struct syle_ap_entry_ops *);

    enum syle_ap_exit_check { SYLE_AP_EXIT_VALID, SYLE_AP_EXIT_SNAPSHOT, SYLE_AP_EXIT_QUALIFICATION };
    enum syle_ap_exit_check syle_ap_check_exit(const struct vm_exit_info *, unsigned id, uint64_t page,
                                               struct vm_exit_receipt *receipt);

    struct syle_ap_collect_ops {
            bool (*safe)(void);
            void (*fatal)(void);
            void (*bad_run)(enum lvs_result, unsigned entry_status);
            bool (*failure)(const char *, bool current_exit);
            bool (*debug_receipt)(struct firmware_ap_cpu *, uint32_t vectoring);
            bool (*gp_receipt)(void);
            bool (*lapic_receipt)(unsigned, unsigned, uint64_t, uint64_t, bool);
            bool (*sync_paging)(struct cpu_control_state *);
            bool windows_policy;
    };
    bool syle_ap_collect_exit(struct firmware_ap_cpu *, unsigned id, enum lvs_result, unsigned vector,
                              const struct syle_ap_collect_ops *);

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
    };
    bool syle_ap_pause_exit(struct firmware_ap_cpu *, uint64_t len, const struct syle_ap_pause_ops *);

    bool syle_ap_mmio_exit(const struct syle_ap_mmio *);

#ifdef __cplusplus
}
#endif
#endif /* SYLE_VM_AP_RUNTIME_H */
