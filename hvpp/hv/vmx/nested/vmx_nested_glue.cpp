#include "nested_ept.h"
#include "nested_vmx.h"
#include "vmx_nested_types.h"
#include "../hw/host.h"
#include "../vmx_backend.hpp"
#include "../../../support/diag.hpp"

extern "C" {
#include "../../../../include/syle/host_log.h"
}

// Private declarations from the formerly separate C compatibility units.
#include <stdbool.h>
#include <stdint.h>

#include "../../../../include/syle/host_cpu.h"
#include "vmx_nested_types.h"
#include "nested_ept.h"
#include "nested_vmx.h"
#ifndef SYLE_VMX_NESTED_MAX_FIELDS
#define SYLE_VMX_NESTED_MAX_FIELDS 96u
#endif

struct nested_vmcs_batch {
        struct {
                uint32_t field;
                uint64_t value;
        } entry[SYLE_VMX_NESTED_MAX_FIELDS];

        unsigned count;
};

#ifdef __cplusplus
    extern "C" {
#endif

    struct lvn_context;

#ifndef SYLE_GUEST_VCPU_COUNT
#ifdef SYLE_GUEST_VCPUS
#define SYLE_GUEST_VCPU_COUNT SYLE_GUEST_VCPUS
#else
#define SYLE_GUEST_VCPU_COUNT 1
#endif
#endif

    struct nested_page_budget {
            uint64_t vmcs;
            unsigned pages;
    };

#if defined(SYLE_RUNTIME_SMP) && (defined(SYLE_HOST_PARALLEL) || defined(SYLE_HOST_SMP))
#define NESTED_L1_CPUS 16u
#elif defined(SYLE_RUNTIME_SMP)
#define NESTED_L1_CPUS 8u
#elif (defined(SYLE_HOST_PARALLEL) || defined(SYLE_HOST_SMP)) && (SYLE_GUEST_VCPU_COUNT > 2)
#define NESTED_L1_CPUS (1u + HOST_AP_LIMIT)
#else
#define NESTED_L1_CPUS SYLE_GUEST_VCPU_COUNT
#endif

/* KVM can initialize every L2 vCPU on the same L1 CPU before running it. */
#if (defined(SYLE_HOST_PARALLEL) || defined(SYLE_HOST_SMP)) && (SYLE_GUEST_VCPU_COUNT > 2)
#define NESTED_PARKED_VMCS (SYLE_GUEST_VCPU_COUNT - 1u)
#else
#define NESTED_PARKED_VMCS (NESTED_L1_CPUS > 1 ? NESTED_L1_CPUS - 1 : 1)
#endif

#if (defined(SYLE_HOST_PARALLEL) || defined(SYLE_HOST_SMP)) && defined(SYLE_NESTED_VMX_TIMER) && NESTED_L1_CPUS > 2
#define SYLE_L2_TSC_SCALING
#endif

    struct nested_l1_context {
            struct nvmx vmcs, parked_vmcs[NESTED_PARKED_VMCS];
            uint64_t last_field;
#ifdef SYLE_KERNEL_DEBUG_NESTED
            uint32_t debug_cr0_exit;
#endif
#if NESTED_L1_CPUS > 2
            unsigned pause_backoff;
#endif
            struct cpu_control_state *l1_mode;
            struct lvn_context *l1_native;
            struct lvs_state *l1_state;
            struct lvs_ops *l1_ops;
            struct fbd_bank *debug;
            uint64_t *l1_page;
            /* L2 cache failure survives entry and virtual VMCS reset; fresh VM only. */
            struct fwb_state cache;
            struct {
                    uint64_t guest_cr0, guest_cr3, guest_cr4, eptp12, entry_count, exit_count, store_count;
                    uint64_t reason, qualification, gpa, vm_instruction_error;
                    uint64_t walk_status, fill_status, attempt, vectoring, exit_rip;
                    uint64_t stage, field, en, sec, event, rip, link;
                    uint8_t interrupt_vector;
                    bool entered, long_mode, unrestricted, suspended, halted, halt_if;
#ifdef SYLE_NESTED_VMX_TIMER
                    uint64_t timer_deadline;
                    bool timer_enabled;
#endif
#ifdef SYLE_L2_TSC_SCALING
                    uint32_t tsc_sequence;
#endif
#ifdef SYLE_TRACE_L2_CLOCK
                    bool trace_timer_pending;
#endif
#if defined(SYLE_HOST_PARALLEL) || defined(SYLE_HOST_SMP)
                    bool prefetched;
                    enum lvs_result outcome;
#endif
            } entry;

            struct nested_ept_sparse composed;
            struct nested_page_budget composed_budget;
            struct {
                    uint64_t root_hpa, eptp;
                    unsigned pages;
            } win_ept;
            uint64_t composed_source;
            /* Both physical VMCS pages stay pinned to the same CPU. A virtual
             * VMCLEAR, VMXOFF or guest teardown ends the VMCS02 lifetime. */
            struct {
                    uint64_t page, fields[SYLE_VMX_NESTED_MAX_FIELDS];
#ifdef SYLE_L2_TSC_SCALING
                    uint64_t tsc_multiplier;
#endif
                    bool launched;
            } cpu;
            struct {
                    uint64_t samples, begin, elapsed, over_period, vmx_ops, ops_begin, ops_total;
                    bool pending, eoi;
            } irq0_cost;
    };

#ifdef __cplusplus
    }
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "vmx_nested_types.h"
#include "nested_vmx.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYLE_VMX_CLEARED_VMCS12_TAG UINT64_C(0x53594c45434c5201)
#define SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT 4u

    /* Pure capability configuration for synthesizing virtual Intel VMX MSRs (0x480..0x492). */
    struct vmx_nested_caps_config {
            bool windows_profile;
            bool pmu_available;
            bool secondary_tsc_scaling;
            bool vmx_timer_enabled;
            uint32_t timer_shift;
            uint64_t extra_cr4;
    };

    /* Host hooks supplied by the owning runtime/backend to execute nested operations. */
    struct vmx_nested_host_hooks {
            void *ctx;
            enum syle_nested_status (*handle_insn)(void *ctx, uint32_t cpu_id, uint32_t reason, uint64_t rip,
                                                   uint32_t insn_len, uint64_t qualification, uint64_t rflags);
            enum syle_nested_status (*handle_msr)(void *ctx, uint32_t cpu_id, uint32_t msr, bool write,
                                                  uint64_t *value);
            enum syle_nested_status (*enter_l2_slice)(void *ctx, uint32_t cpu_id, uint64_t budget, uint64_t *consumed);
            bool (*quiesce)(void *ctx);
            bool (*release)(void *ctx);
    };

    /* Fail-closed VMX nested engine wrapper implementing syle_nested_ops. */
    struct vmx_nested_engine {
            struct vmx_nested_host_hooks hooks;
            bool bound;
            bool quiesced;
            bool released;
            bool failed;
    };

    /* Pure VMX nested MSR helpers (zero host-global dependency). */
    bool vmx_nested_msr_supported(uint32_t msr);
    bool vmx_nested_capability_msr(uint32_t msr, const struct vmx_nested_caps_config *cfg, uint64_t *value);

    /* Pure VMCS12 cleared-region persistence and parking helpers. */
    struct nvmx *vmx_nested_find_parked(struct nvmx *parked, unsigned count, uint64_t page);
    bool vmx_nested_bind_cleared_region(struct nvmx *vmcs, uint64_t page, bool clear, void *ram_ctx,
                                        bool (*read_ram)(void *, uint64_t, void *, size_t));
    bool vmx_nested_save_cleared_region(uint64_t page, const uint64_t fields[NVMX_FIELDS], void *ram_ctx,
                                        bool (*write_ram)(void *, uint64_t, const void *, size_t));

    /* Bind a VMX nested engine instance and export its vendor-neutral syle_nested_ops table. */
    bool vmx_nested_engine_bind(struct vmx_nested_engine *engine, const struct vmx_nested_host_hooks *hooks,
                                struct syle_nested_ops *out_ops);

#ifdef __cplusplus
    }
#endif

#include <stdbool.h>
#include <stdint.h>


#ifdef __cplusplus
extern "C++" {
    extern "C" {
#endif

    /* Narrow callback table for VMCS02<->VMCS12 reflection, exit save, and event reentry. */
    struct vmx_nested_vmcs_io {
            void *ctx;
            bool windows_profile;
            uint64_t switchable_cr4;
            uint32_t *pmu_global_out; /* Optional (Windows profile); receives host IA32_PERF_GLOBAL_CTRL. */

            bool (*vmcs_read)(void *ctx, uint32_t field, uint64_t *out);
            bool (*vmcs_write)(void *ctx, uint32_t field, uint64_t value);
            bool (*batch_exec)(void *ctx, struct nested_vmcs_batch *batch, bool write);
            void (*on_cr_mismatch)(void *ctx, uint64_t cr0, uint64_t cr3, uint64_t cr4,
                                   uint64_t cur_cr0, uint64_t cur_cr3, uint64_t cur_cr4);
    };

    bool vmx_nested_batch_add(struct nested_vmcs_batch *b, uint32_t field, uint64_t value);
    bool vmx_nested_event_has_len(uint64_t info);
    bool vmx_nested_event_valid(uint64_t info);
    bool vmx_nested_reentry_event(struct nested_l1_context *ctx, const struct vmx_nested_vmcs_io *io);
    bool vmx_nested_reflect_host(struct nested_l1_context *ctx, const struct vmx_nested_vmcs_io *io);
    bool vmx_nested_save_exit(struct nested_l1_context *ctx, const struct vmx_nested_vmcs_io *io,
                              const uint32_t *plan_encodings, unsigned plan_count);
    bool vmx_nested_sync_irq_window(struct nested_l1_context *ctx, const struct vmx_nested_vmcs_io *io,
                                    uint64_t vmcs12_primary, bool want);
    bool vmx_nested_preempt_ticks(bool windows_profile, bool timer_enabled, uint64_t timer_deadline,
                                  uint32_t timer_shift, void *clock_ctx,
                                  bool (*sample_tsc)(void *ctx, uint64_t *tsc_out), uint64_t *ticks_out);
    bool vmx_nested_debug_cr0_exit(uint64_t reason, uint64_t qualification, uint32_t msr);
    int vmx_nested_cache_intercept_policy(const struct nvmx *vmcs, uint64_t reason, uint64_t sec);

#ifdef __cplusplus
    }
#endif

#ifdef __cplusplus
#include <cstdint>


namespace syle::vmx {

    [[nodiscard]] bool batch_add(nested_vmcs_batch &batch, uint32_t field, uint64_t value) noexcept;
    [[nodiscard]] bool event_has_len(uint64_t info) noexcept;
    [[nodiscard]] bool event_valid(uint64_t info) noexcept;
    [[nodiscard]] bool reentry_event(nested_l1_context &ctx, const vmx_nested_vmcs_io &io) noexcept;
    [[nodiscard]] bool reflect_host(nested_l1_context &ctx, const vmx_nested_vmcs_io &io) noexcept;
    [[nodiscard]] bool save_exit(nested_l1_context &ctx, const vmx_nested_vmcs_io &io,
                                 const uint32_t *plan_encodings, unsigned plan_count) noexcept;
    [[nodiscard]] bool sync_irq_window(nested_l1_context &ctx, const vmx_nested_vmcs_io &io,
                                       uint64_t vmcs12_primary, bool want) noexcept;
    [[nodiscard]] bool preempt_ticks(bool windows_profile, bool timer_enabled, uint64_t timer_deadline,
                                     uint32_t timer_shift, void *clock_ctx,
                                     bool (*sample_tsc)(void *ctx, uint64_t *tsc_out),
                                     uint64_t &ticks_out) noexcept;
    [[nodiscard]] bool debug_cr0_exit(uint64_t reason, uint64_t qualification, uint32_t msr) noexcept;
    [[nodiscard]] int cache_intercept_policy(const nvmx &vmcs, uint64_t reason, uint64_t sec) noexcept;

}  // namespace syle::vmx
}
#endif /* __cplusplus */

#include <stdbool.h>
#include <stdint.h>

#include "nested_ept.h"

#ifdef __cplusplus
extern "C++" {
    extern "C" {
#endif

    struct vmx_nested_win_ept_state {
            uint64_t root_hpa;
            uint64_t eptp;
            unsigned pages;
    };

    struct vmx_nested_shadow_ept_io {
            void *ctx;
            uint64_t vmcs_page;
            uint64_t (*alloc_page)(void *ctx);
            bool (*is_forbidden_page)(void *ctx, uint64_t hpa, uint64_t vmcs_page);
            uint64_t *(*map_page)(void *ctx, uint64_t hpa);
            bool (*wb_page)(void *ctx, uint64_t hpa);
            bool (*release_page)(void *ctx, uint64_t hpa);
            bool (*flush_ept)(void *ctx, uint64_t eptp);
            bool (*ram_page)(void *ctx, uint64_t gpa, uint8_t access, uint64_t *hpa, const uint64_t **view,
                             uint8_t *perms);
            void (*fatal_abort)(void *ctx);
    };

    bool vmx_nested_win_ept_init(struct vmx_nested_win_ept_state *st, const struct vmx_nested_shadow_ept_io *io);
    bool vmx_nested_win_ept_reset(struct vmx_nested_win_ept_state *st, const struct vmx_nested_shadow_ept_io *io);
    void vmx_nested_win_ept_drop(struct vmx_nested_win_ept_state *st, const struct vmx_nested_shadow_ept_io *io);
    bool vmx_nested_windows_wb_ram(const struct vmx_nested_shadow_ept_io *io, const struct nested_ept_result *r);
    bool vmx_nested_win_ept_fill_2m(struct vmx_nested_win_ept_state *st, const struct vmx_nested_shadow_ept_io *io,
                                    uint64_t eptp12, unsigned physical_bits, uint64_t base,
                                    const struct nested_ept_result *r);

#ifdef __cplusplus
    }
#endif

#ifdef __cplusplus
#include <cstdint>


namespace syle::vmx {

    [[nodiscard]] bool win_ept_init(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io) noexcept;
    [[nodiscard]] bool win_ept_reset(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io) noexcept;
    void win_ept_drop(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io) noexcept;
    [[nodiscard]] bool windows_wb_ram(const vmx_nested_shadow_ept_io &io, const nested_ept_result &r) noexcept;
    [[nodiscard]] bool win_ept_fill_2m(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io,
                                       uint64_t eptp12, unsigned physical_bits, uint64_t base,
                                       const nested_ept_result &r) noexcept;

}  // namespace syle::vmx
}
#endif /* __cplusplus */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nested_vmx.h"


#ifdef __cplusplus
extern "C++" {
    extern "C" {
#endif

    /* Narrow vendor-local host I/O table for the compiled C++20 L1 VMX instruction executor.
     * Isolates all L1 VMX instruction semantics (VMXON..INVVPID, VMCS12 parking, Windows PMU/VPID
     * entry checks) from firmware.c globals. */
    struct vmx_nested_glue;
    struct vmx_nested_insn_io {
            void *ctx;
            struct nvmx *vmcs;
            struct nvmx *parked_vmcs;
            unsigned parked_count;
            uint64_t *last_field;
            uint64_t *vmx_ops_counter;
            struct vmx_nested_caps_config caps;
            bool l1_vmxe_active;
            bool l1_ia32e;
            bool l1_pic_active;

            bool (*vmcs_read)(void *ctx, uint32_t field, uint64_t *out);
            bool (*vmcs_write)(void *ctx, uint32_t field, uint64_t value);
            bool (*gpr_read)(void *ctx, unsigned reg, uint64_t *out);
            bool (*gpr_write)(void *ctx, unsigned reg, uint64_t value);
            bool (*cs_identity)(void *ctx, uint64_t cs, uint64_t ar);
            size_t (*fetch_insn)(void *ctx, uint64_t rip, uint8_t out[15]);
            bool (*translate_gva)(void *ctx, uint64_t ea, bool write, uint64_t *gpa_out);
            bool (*ram_range)(void *ctx, uint64_t gpa, size_t len);
            bool (*read_ram)(void *ctx, uint64_t gpa, void *out, size_t len);
            bool (*write_ram)(void *ctx, uint64_t gpa, const void *src, size_t len);
            bool (*other_cpu_owns_region)(void *ctx, uint64_t page);
            // Borrowed for a synchronous instruction; pure MSR queries do not use it.
            const struct vmx_nested_glue *execution;
    };

    /* Execute an intercepted L1 VMX instruction (reasons 19..27, 50, 53). */
    bool vmx_nested_execute_root_insn(const struct vmx_nested_insn_io *io, uint64_t reason, uint64_t rip,
                                      uint64_t len, uint64_t qualification, uint64_t flags);

    /* Read an intercepted L1 nested MSR (0x1d9, 0x277, or 0x480..0x492). */
    bool vmx_nested_read_msr_value(const struct vmx_nested_insn_io *io, uint32_t msr, uint64_t *value);

#ifdef __cplusplus
    }
#endif

#ifdef __cplusplus
#include <cstdint>


namespace syle::vmx {

    /* Freestanding C++20 L1 VMX instruction executor & VMCS12 parking/switch engine. */
    [[nodiscard]] bool execute_root_instruction(const vmx_nested_insn_io &io, uint64_t reason, uint64_t rip,
                                                uint64_t len, uint64_t qualification, uint64_t flags) noexcept;

    [[nodiscard]] bool read_nested_msr(const vmx_nested_insn_io &io, uint32_t msr, uint64_t &value) noexcept;

}  // namespace syle::vmx
}
#endif /* __cplusplus */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C++" {
extern "C" {
#endif

#include "nested_vmx.h"

struct vmx_nested_rdtsc_io {
    void *ctx;
    bool (*rd)(void *ctx, uint32_t field, uint64_t *value);
    bool (*wr)(void *ctx, uint32_t field, uint64_t value);
    bool (*sample_tsc)(void *ctx, uint64_t *sample_tsc_out);
};

struct vmx_nested_rdtsc_result {
    uint64_t sample_tsc;
    uint64_t offset;
    uint64_t value;
    uint64_t cs;
};

struct vmx_nested_cache_io {
    void *ctx;
    bool (*ordering_barrier)(void *ctx);
    bool (*cache_maintain)(void *ctx, bool *attempted);
    bool (*wr)(void *ctx, uint32_t field, uint64_t value);
    bool (*reentry_event)(void *ctx);
};

/* Emulate an L2 RDTSC VM-exit using VMCS12 primary controls and TSC offset. */
bool vmx_nested_emulate_rdtsc(const struct nvmx *vmcs12, uint64_t tsc_origin, uint64_t gpr[15],
                              const struct vmx_nested_rdtsc_io *io, struct vmx_nested_rdtsc_result *out);

/* Compute L2 hardware TSC scaling sequence and effective VMCS02 offset. */
uint32_t vmx_nested_compute_tsc_sequence(const struct nvmx *vmcs12, uint32_t verified_sequence,
                                         bool sequence_valid, uint64_t vmx_multiplier, uint64_t vmx_offset,
                                         uint64_t tsc_origin, uint64_t host_primary_caps,
                                         uint64_t host_secondary_caps, uint64_t *offset_out);

/* Stage a fallback to trapped L2 RDTSC after an epoch change. The caller
 * supplies staging callbacks and publishes the staged state only after commit. */
bool vmx_nested_revalidate_tsc_scaling(uint32_t *entry_tsc_sequence, bool sequence_valid, const uint32_t *plan_fields,
                                       unsigned plan_count, uint64_t *cpu_fields, void *ctx,
                                       bool (*write_field)(void *ctx, uint32_t field, uint64_t value));

/* Decide whether an L2 WBINVD exit (reason 54) is intercepted by L1 secondary controls. */
int vmx_nested_cache_intercept(uint64_t reason, uint64_t sec_ctrl, bool primary_ok, uint64_t primary_ctrl);

/* Execute a two-phase L2 cache maintenance / ordering barrier + retirement transaction. */
bool vmx_nested_cache_complete(bool *cache_failed, bool *cache_busy, uint64_t next_rip, uint64_t flags,
                               uint64_t blocking, bool ordering_only, const struct vmx_nested_cache_io *io);

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
namespace syle::vmx {

    constexpr uint32_t kL2TscOffsetBit = 1u << 3;
    constexpr uint32_t kL2RdtscExitBit = 1u << 12;
    constexpr uint32_t kL2TscScaleBit = 1u << 25;

    bool nested_emulate_rdtsc(const nvmx &vmcs12, uint64_t tsc_origin, uint64_t gpr[15],
                              const vmx_nested_rdtsc_io &io, vmx_nested_rdtsc_result *out) noexcept;

    uint32_t nested_compute_tsc_sequence(const nvmx &vmcs12, uint32_t verified_sequence, bool sequence_valid,
                                         uint64_t vmx_multiplier, uint64_t vmx_offset, uint64_t tsc_origin,
                                         uint64_t host_primary_caps, uint64_t host_secondary_caps,
                                         uint64_t &offset_out) noexcept;

    bool nested_revalidate_tsc_scaling(uint32_t &entry_tsc_sequence, bool sequence_valid, const uint32_t *plan_fields,
                                       unsigned plan_count, uint64_t *cpu_fields, void *ctx,
                                       bool (*write_field)(void *ctx, uint32_t field, uint64_t value)) noexcept;

    int nested_cache_intercept(uint64_t reason, uint64_t sec_ctrl, bool primary_ok, uint64_t primary_ctrl) noexcept;

    bool nested_cache_complete(bool &cache_failed, bool &cache_busy, uint64_t next_rip, uint64_t flags,
                               uint64_t blocking, bool ordering_only, const vmx_nested_cache_io &io) noexcept;

}  // namespace syle::vmx
}
#endif /* __cplusplus */

#include <stddef.h>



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

namespace {

    constexpr uint64_t kVmxCr4PceBit = UINT64_C(1) << 8;

    bool is_msr_supported(uint32_t msr) noexcept {
        return msr == 0x1d9u || msr == 0x277u || (msr >= 0x480u && msr <= 0x492u);
    }

    bool read_capability_msr(uint32_t msr, const vmx_nested_caps_config &cfg, uint64_t &value) noexcept {
        constexpr uint32_t kPrimary = (1u << 2) | (1u << 3) | (1u << 7) | (1u << 9) | (1u << 10) | (1u << 11) |
                                      (1u << 15) | (1u << 16) | (1u << 19) | (1u << 20) | (1u << 23) | (1u << 24) |
                                      (1u << 29) | (1u << 31);
        uint32_t effective_msr = msr;
        if (cfg.windows_profile && effective_msr >= 0x48du && effective_msr <= 0x490u)
            effective_msr = 0x481u + (effective_msr - 0x48du);

        switch (effective_msr) {
            case 0x480u:
                value = NVMX_REVISION | (UINT64_C(4096) << 32) | (UINT64_C(6) << 50);
                if (cfg.windows_profile)
                    value |= UINT64_C(1) << 55;
                return true;
            case 0x481u:
                value = UINT64_C(9) << 32;
                if (cfg.vmx_timer_enabled)
                    value |= UINT64_C(1) << 38;
                return true;
            case 0x482u:
                value = static_cast<uint64_t>(kPrimary) << 32;
                return true;
            case 0x483u:
                value = UINT64_C(0x8204) << 32;
                if (cfg.windows_profile && cfg.pmu_available)
                    value |= UINT64_C(1) << 44;
                return true;
            case 0x484u:
                value = UINT64_C(0x204) << 32;
                if (cfg.windows_profile && cfg.pmu_available)
                    value |= UINT64_C(1) << 45;
                return true;
            case 0x491u:
            case 0x492u:
                value = 0;
                return true;
            case 0x485u:
                value = cfg.vmx_timer_enabled ? static_cast<uint64_t>(cfg.timer_shift) : 0u;
                return true;
            case 0x486u:
                value = 0x80000021u;
                return true;
            case 0x487u:
                value = 0xe005003fu;
                return true;
            case 0x488u:
                value = 0x2000u;
                return true;
            case 0x489u:
                value = 0x26f8u | kVmxCr4PceBit;
                if (cfg.windows_profile)
                    value |= cfg.extra_cr4;
                return true;
            case 0x48au:
                value = 0x2eu;
                return true;
            case 0x48bu:
                value = UINT64_C(2) << 32;
                if (cfg.windows_profile)
                    value |= UINT64_C(1) << 37;
                if (cfg.secondary_tsc_scaling)
                    value |= UINT64_C(1) << 39;
                return true;
            case 0x48cu:
                value = (1u << 6) | (1u << 14) | (1u << 20) | (1u << 25) | (1u << 26);
                if (cfg.windows_profile)
                    value |= (1u << 16) | (1u << 17) | (UINT64_C(0xf01) << 32);
                return true;
            default:
                return false;
        }
    }

    nvmx *find_parked(nvmx *parked, unsigned count, uint64_t page) noexcept {
        if (!parked)
            return nullptr;
        for (unsigned i = 0; i < count; ++i) {
            if (parked[i].active && parked[i].current == page)
                return &parked[i];
        }
        return nullptr;
    }

    bool bind_cleared_region(nvmx &vmcs, uint64_t page, bool clear, void *ram_ctx,
                                            bool (*read_ram)(void *, uint64_t, void *, size_t)) noexcept {
        if (!read_ram)
            return false;
        uint64_t tag = 0;
        uint64_t fields[NVMX_FIELDS]{};
        if (!read_ram(ram_ctx, page + 8u, &tag, sizeof(tag)))
            return false;
        if (tag != SYLE_VMX_CLEARED_VMCS12_TAG)
            return clear && nvmx_bind_cleared(&vmcs, page, nullptr);
        return read_ram(ram_ctx, page + 16u, fields, sizeof(fields)) && nvmx_bind_cleared(&vmcs, page, fields);
    }

    bool save_cleared_region(uint64_t page, const uint64_t fields[NVMX_FIELDS], void *ram_ctx,
                                            bool (*write_ram)(void *, uint64_t, const void *, size_t)) noexcept {
        if (!fields || !write_ram)
            return false;
        constexpr uint64_t kTag = SYLE_VMX_CLEARED_VMCS12_TAG;
        return write_ram(ram_ctx, page + 16u, fields, sizeof(uint64_t) * NVMX_FIELDS) &&
               write_ram(ram_ctx, page + 8u, &kTag, sizeof(kTag));
    }

}  // namespace

/* Thin C ABI bridge for legacy C firmware runtime callers. */
namespace {

    bool c_ops_is_msr_supported(void *raw, uint32_t msr) {
        const auto *e = static_cast<const vmx_nested_engine *>(raw);
        return e && e->bound && !e->released && !e->failed && is_msr_supported(msr);
    }

    syle_nested_status c_ops_handle_insn(void *raw, uint32_t cpu_id, uint32_t reason, uint64_t rip, uint32_t insn_len,
                                         uint64_t qualification, uint64_t rflags) {
        auto *e = static_cast<vmx_nested_engine *>(raw);
        if (!e || !e->bound || e->quiesced || e->released || e->failed)
            return SYLE_NESTED_FAULT;
        if (!e->hooks.handle_insn)
            return SYLE_NESTED_NOT_HANDLED;
        const syle_nested_status st =
            e->hooks.handle_insn(e->hooks.ctx, cpu_id, reason, rip, insn_len, qualification, rflags);
        if (st == SYLE_NESTED_FAULT)
            e->failed = true;
        return st;
    }

    syle_nested_status c_ops_handle_msr(void *raw, uint32_t cpu_id, uint32_t msr, bool write, uint64_t *value) {
        auto *e = static_cast<vmx_nested_engine *>(raw);
        if (!e || !e->bound || e->quiesced || e->released || e->failed || !value)
            return SYLE_NESTED_FAULT;
        if (!e->hooks.handle_msr)
            return SYLE_NESTED_NOT_HANDLED;
        const syle_nested_status st = e->hooks.handle_msr(e->hooks.ctx, cpu_id, msr, write, value);
        if (st == SYLE_NESTED_FAULT)
            e->failed = true;
        return st;
    }

    syle_nested_status c_ops_enter_l2_slice(void *raw, uint32_t cpu_id, uint64_t budget, uint64_t *consumed) {
        auto *e = static_cast<vmx_nested_engine *>(raw);
        if (!e || !e->bound || e->quiesced || e->released || e->failed)
            return SYLE_NESTED_FAULT;
        if (!e->hooks.enter_l2_slice)
            return SYLE_NESTED_NOT_HANDLED;
        const syle_nested_status st = e->hooks.enter_l2_slice(e->hooks.ctx, cpu_id, budget, consumed);
        if (st == SYLE_NESTED_FAULT)
            e->failed = true;
        return st;
    }

    bool c_ops_quiesce(void *raw) {
        auto *e = static_cast<vmx_nested_engine *>(raw);
        if (!e || !e->bound || e->released)
            return false;
        if (e->hooks.quiesce && !e->hooks.quiesce(e->hooks.ctx)) {
            e->failed = true;
            return false;
        }
        e->quiesced = true;
        return true;
    }

    bool c_ops_release(void *raw) {
        auto *e = static_cast<vmx_nested_engine *>(raw);
        if (!e || !e->bound)
            return false;
        if (e->released)
            return true;
        if (e->hooks.release && !e->hooks.release(e->hooks.ctx)) {
            e->failed = true;
            return false;
        }
        e->quiesced = true;
        e->released = true;
        return true;
    }

}  // namespace

extern "C" {

bool vmx_nested_msr_supported(uint32_t msr) {
    return is_msr_supported(msr);
}

bool vmx_nested_capability_msr(uint32_t msr, const struct vmx_nested_caps_config *cfg, uint64_t *value) {
    return cfg && value && read_capability_msr(msr, *cfg, *value);
}

struct nvmx *vmx_nested_find_parked(struct nvmx *parked, unsigned count, uint64_t page) {
    return find_parked(parked, count, page);
}

bool vmx_nested_bind_cleared_region(struct nvmx *vmcs, uint64_t page, bool clear, void *ram_ctx,
                                    bool (*read_ram)(void *, uint64_t, void *, size_t)) {
    return vmcs && bind_cleared_region(*vmcs, page, clear, ram_ctx, read_ram);
}

bool vmx_nested_save_cleared_region(uint64_t page, const uint64_t fields[NVMX_FIELDS], void *ram_ctx,
                                    bool (*write_ram)(void *, uint64_t, const void *, size_t)) {
    return save_cleared_region(page, fields, ram_ctx, write_ram);
}

bool vmx_nested_engine_bind(struct vmx_nested_engine *engine, const struct vmx_nested_host_hooks *hooks,
                            struct syle_nested_ops *out_ops) {
    if (!engine || !hooks || !out_ops)
        return false;
    *engine = vmx_nested_engine{*hooks, true, false, false, false};
    *out_ops = syle_nested_ops{
        engine,
        c_ops_is_msr_supported,
        c_ops_handle_insn,
        c_ops_handle_msr,
        c_ops_enter_l2_slice,
        c_ops_quiesce,
        c_ops_release,
    };
    return true;
}


#ifdef SYLE_NESTED_VMX
constinit struct nested_l1_context syle_nested_l1_bank[NESTED_L1_CPUS]{};
constinit struct vmx_nested_engine syle_nested_engine_storage{};
#endif

}  // extern "C"

namespace syle::vmx {

    bool backend::nested_capability_msr(uint32_t msr, bool extended_profile, bool vmx_timer_enabled,
                                        uint64_t &val) noexcept {
        static_assert(backend::kDefaultNestedTimerShift == SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT,
                      "kDefaultNestedTimerShift mismatch");
        vmx_nested_caps_config cfg{};
        cfg.windows_profile = extended_profile;
        cfg.vmx_timer_enabled = vmx_timer_enabled;
        cfg.timer_shift = vmx_timer_enabled ? SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT : 0u;
        return vmx_nested_capability_msr(msr, &cfg, &val);
    }

    bool backend::read_nested_msr(void *ctx, uint32_t msr, uint64_t &val) noexcept {
        const auto *n = static_cast<const nested *>(ctx);
        bool extended = false, timer = false;
        if (!n || !n->runtime_profile(extended, timer))
            return false;
        if (msr == 0x3au) {
            val = UINT64_C(0x5);
            return true;
        }
        return nested_capability_msr(msr, extended, timer, val);
    }

}  // namespace syle::vmx

namespace syle::vmx {

    namespace {

        bool is_canonical(uint64_t addr) noexcept {
            const uint64_t top = addr >> 47;
            return top == 0u || top == 0x1ffffu;
        }

    }  // namespace

    bool batch_add(nested_vmcs_batch &batch, uint32_t field, uint64_t value) noexcept {
        if (batch.count >= SYLE_VMX_NESTED_MAX_FIELDS)
            return false;
        const unsigned i = batch.count++;
        batch.entry[i].field = field;
        batch.entry[i].value = value;
        return true;
    }

    bool event_has_len(uint64_t info) noexcept {
        const unsigned type = static_cast<unsigned>((info >> 8) & 7u);
        return (info & (1u << 31)) != 0u && type >= 4u && type <= 6u;
    }

    bool event_valid(uint64_t info) noexcept {
        if (!(info & (1u << 31)))
            return true;
        if (info & ~UINT64_C(0x80000fff))
            return false;
        const unsigned type = static_cast<unsigned>((info >> 8) & 7u);
        const unsigned vector = static_cast<unsigned>(info & 255u);
        if (type == 0u || type == 4u)
            return !(info & (1u << 11));
        if (type == 2u)
            return vector == 2u && !(info & (1u << 11));
        if (type == 5u)
            return vector == 1u && !(info & (1u << 11));
        if (type == 6u)
            return (vector == 3u || vector == 4u) && !(info & (1u << 11));
        if (type != 3u || vector >= 32u)
            return false;
        constexpr uint32_t kErrorVectors = 0x60227d00u;
        return ((info & (1u << 11)) != 0u) == ((kErrorVectors & (1u << vector)) != 0u);
    }

    bool reentry_event(nested_l1_context &ctx, const vmx_nested_vmcs_io &io) noexcept {
        if (!io.vmcs_read || !io.vmcs_write)
            return false;
        uint64_t vectoring = 0, err = 0;
        if (!io.vmcs_read(io.ctx, 0x4408u, &vectoring))
            return false;
        ctx.entry.vectoring = vectoring;
        if (!(vectoring & (1u << 31)))
            vectoring = 0;
        if (!event_valid(vectoring))
            return false;
        if ((vectoring & (1u << 11)) && (!io.vmcs_read(io.ctx, 0x440au, &err) || !io.vmcs_write(io.ctx, 0x4018u, err)))
            return false;
        if (event_has_len(vectoring)) {
            uint64_t len = 0;
            if (!io.vmcs_read(io.ctx, 0x440cu, &len) || !len || len > 15u || !io.vmcs_write(io.ctx, 0x401au, len))
                return false;
        }
        return io.vmcs_write(io.ctx, 0x4016u, vectoring);
    }

    bool reflect_host(nested_l1_context &ctx, const vmx_nested_vmcs_io &io) noexcept {
        if (!ctx.l1_mode || !io.batch_exec)
            return false;
        uint64_t cr0 = 0, cr3 = 0, cr4 = 0;
        if (!nvmx_peek(&ctx.vmcs, 0x6c00u, &cr0) || !nvmx_peek(&ctx.vmcs, 0x6c02u, &cr3) ||
            !nvmx_peek(&ctx.vmcs, 0x6c04u, &cr4))
            return false;
        const uint64_t switchable = io.windows_profile ? io.switchable_cr4 : 0u;
        if (cr0 != ctx.l1_mode->cr0 || cr3 != ctx.l1_mode->cr3 || ((cr4 ^ ctx.l1_mode->cr4) & ~switchable)) {
            if (io.on_cr_mismatch)
                io.on_cr_mismatch(io.ctx, cr0, cr3, cr4, ctx.l1_mode->cr0, ctx.l1_mode->cr3, ctx.l1_mode->cr4);
            return false;
        }

        static constexpr uint32_t kFrom[] = {0x4c00u, 0x6c10u, 0x6c12u, 0x6c06u, 0x6c08u,
                                             0x6c0au, 0x6c0cu, 0x6c0eu, 0x6c14u, 0x6c16u};
        static constexpr uint32_t kTo[] = {0x482au, 0x6824u, 0x6826u, 0x680eu, 0x6810u,
                                           0x6814u, 0x6816u, 0x6818u, 0x681cu, 0x681eu};
        nested_vmcs_batch batch{};
        for (unsigned i = 0; i < sizeof(kFrom) / sizeof(kFrom[0]); ++i) {
            uint64_t v = 0;
            if (!nvmx_peek(&ctx.vmcs, kFrom[i], &v) || (i != 0u && !is_canonical(v)) || !batch_add(batch, kTo[i], v))
                return false;
        }
        for (unsigned i = 0; i < 8u; ++i) {
            uint64_t sel = 0;
            if (i != 6u && (!nvmx_peek(&ctx.vmcs, 0xc00u + 2u * (i == 7u ? 6u : i), &sel) || (sel & 7u)))
                return false;
            if ((i == 1u || i == 7u) && !sel)
                return false;
            const uint64_t ar = (i == 1u) ? 0xa09bu : (i == 7u) ? 0x8bu : (sel ? 0xc093u : 0x10000u);
            if (!batch_add(batch, 0x800u + 2u * i, sel) || !batch_add(batch, 0x4814u + 2u * i, ar) ||
                !batch_add(batch, 0x4800u + 2u * i, (i == 7u) ? 103u : UINT32_MAX))
                return false;
            if ((i < 4u || i == 6u) && !batch_add(batch, 0x6806u + 2u * i, 0u))
                return false;
        }
        if (io.windows_profile) {
            uint64_t exit_ctrl = 0, host_ctrl = 0;
            if (!nvmx_peek(&ctx.vmcs, 0x400cu, &exit_ctrl))
                return false;
            if (exit_ctrl & (1u << 12)) {
                if (!nvmx_peek(&ctx.vmcs, 0x2c04u, &host_ctrl) || !gpm_valid_global(host_ctrl))
                    return false;
                if (io.pmu_global_out)
                    *io.pmu_global_out = static_cast<uint32_t>(host_ctrl);
            }
        }
        if (cr4 != ctx.l1_mode->cr4 &&
            (!batch_add(batch, 0x6804u, cr4 | 0x2000u) || !batch_add(batch, 0x6006u, cr4)))
            return false;
        const bool ok = batch_add(batch, 0x4810u, 0xffffu) && batch_add(batch, 0x4812u, 0xffffu) &&
                        batch_add(batch, 0x6820u, 2u) && batch_add(batch, 0x681au, 0x400u) &&
                        batch_add(batch, 0x2802u, 0u) && batch_add(batch, 0x4824u, 0u) &&
                        batch_add(batch, 0x4826u, 0u) && batch_add(batch, 0x6822u, 0u) &&
                        io.batch_exec(io.ctx, &batch, true);
        if (ok)
            ctx.l1_mode->cr4 = cr4;
        return ok;
    }

    bool save_exit(nested_l1_context &ctx, const vmx_nested_vmcs_io &io, const uint32_t *plan_encodings,
                   unsigned plan_count) noexcept {
        if (!io.batch_exec || !io.vmcs_read || !plan_encodings || plan_count > SYLE_VMX_NESTED_MAX_FIELDS)
            return false;
        if (!nvmx_entry_commit(&ctx.vmcs))
            return false;
        nested_vmcs_batch batch{};
        unsigned slots[SYLE_VMX_NESTED_MAX_FIELDS]{};
        unsigned guest_count = 0;
        for (unsigned i = 0; i < plan_count; ++i) {
            const uint32_t field = plan_encodings[i];
            if (((field >> 10) & 3u) != 2u || field == 0x482eu || field == 0x2804u || field == 0x2806u)
                continue;
            if (!batch_add(batch, field, 0u))
                return false;
            slots[guest_count++] = i;
        }
        static constexpr uint32_t kExitFields[] = {0x4402u, 0x4404u, 0x4408u, 0x440cu, 0x440eu};
        for (uint32_t ef : kExitFields) {
            if (!batch_add(batch, ef, 0u))
                return false;
        }
        if (!io.batch_exec(io.ctx, &batch, false))
            return false;
        for (unsigned i = 0; i < batch.count; ++i) {
            const uint64_t value = batch.entry[i].value;
            if (!nvmx_exit_store(&ctx.vmcs, batch.entry[i].field, value))
                return false;
            if (i < guest_count)
                ctx.cpu.fields[slots[i]] = value;
        }
        const uint64_t vectoring = batch.entry[guest_count + 2u].value;
        uint64_t vector_error = 0;
        if ((vectoring & 0x80000800u) == 0x80000800u &&
            (!io.vmcs_read(io.ctx, 0x440au, &vector_error) || !nvmx_exit_store(&ctx.vmcs, 0x440au, vector_error)))
            return false;
        if (ctx.entry.reason == 0u) {
            const uint64_t info = batch.entry[guest_count + 1u].value;
            uint64_t error = 0;
            if ((info & (1u << 11)) &&
                (!io.vmcs_read(io.ctx, 0x4406u, &error) || !nvmx_exit_store(&ctx.vmcs, 0x4406u, error)))
                return false;
        }
        if (ctx.entry.reason == 1u) {
            if (!nvmx_exit_store(&ctx.vmcs, 0x4402u, 1u) ||
                !nvmx_exit_store(&ctx.vmcs, 0x4404u, 0x80000000u | ctx.entry.interrupt_vector))
                return false;
        }
        if (ctx.entry.reason == 49u) {
            if (!nvmx_exit_store(&ctx.vmcs, 0x4402u, 49u) || !nvmx_exit_store(&ctx.vmcs, 0x2400u, ctx.entry.gpa))
                return false;
        }
        if (ctx.entry.reason == 48u) {
            uint64_t gla = 0;
            if (!nvmx_exit_store(&ctx.vmcs, 0x2400u, ctx.entry.gpa))
                return false;
            if ((ctx.entry.qualification & 128u) &&
                (!io.vmcs_read(io.ctx, 0x640au, &gla) || !nvmx_exit_store(&ctx.vmcs, 0x640au, gla)))
                return false;
        }
        return nvmx_exit_store(&ctx.vmcs, 0x6400u, ctx.entry.qualification) && nvmx_return_from_l2(&ctx.vmcs);
    }

    bool sync_irq_window(nested_l1_context &ctx, const vmx_nested_vmcs_io &io, uint64_t vmcs12_primary,
                         bool want) noexcept {
        if (!io.vmcs_read || !io.vmcs_write)
            return false;
        uint64_t primary = 0;
        if (!io.vmcs_read(io.ctx, 0x4002u, &primary))
            return false;
        const bool need = want || ((vmcs12_primary & (1u << 2)) != 0u);
        const uint64_t target = need ? (primary | (1u << 2)) : (primary & ~(UINT64_C(1) << 2));
        (void)ctx;
        return target == primary || io.vmcs_write(io.ctx, 0x4002u, target);
    }

    bool preempt_ticks(bool windows_profile, bool timer_enabled, uint64_t timer_deadline, uint32_t timer_shift,
                       void *clock_ctx, bool (*sample_tsc)(void *ctx, uint64_t *tsc_out),
                       uint64_t &ticks_out) noexcept {
        uint64_t now_tsc = 0;
        if (timer_enabled && (!sample_tsc || !sample_tsc(clock_ctx, &now_tsc)))
            return false;
        ticks_out = nested::timer_ticks(windows_profile, timer_deadline, now_tsc, timer_shift, timer_enabled);
        return true;
    }

    bool debug_cr0_exit(uint64_t reason, uint64_t qualification, uint32_t msr) noexcept {
        return reason == 0u || (reason == 28u && (qualification & 15u) == 0u) ||
               (reason == 31u && (msr == 0x486u || msr == 0x487u));
    }

    int cache_intercept_policy(const nvmx &vmcs, uint64_t reason, uint64_t sec) noexcept {
        if (reason != 54u)
            return 0;
        uint64_t primary = 0;
        if (!nvmx_peek(&vmcs, 0x4002u, &primary))
            return -1;
        return ((primary & (UINT64_C(1) << 31)) != 0u && (sec & (UINT64_C(1) << 6)) != 0u) ? 1 : 0;
    }

}  // namespace syle::vmx

extern "C" {

bool vmx_nested_batch_add(struct nested_vmcs_batch *b, uint32_t field, uint64_t value) {
    return b && syle::vmx::batch_add(*b, field, value);
}

bool vmx_nested_event_has_len(uint64_t info) {
    return syle::vmx::event_has_len(info);
}

bool vmx_nested_event_valid(uint64_t info) {
    return syle::vmx::event_valid(info);
}

bool vmx_nested_reentry_event(struct nested_l1_context *ctx, const struct vmx_nested_vmcs_io *io) {
    return ctx && io && syle::vmx::reentry_event(*ctx, *io);
}

bool vmx_nested_reflect_host(struct nested_l1_context *ctx, const struct vmx_nested_vmcs_io *io) {
    return ctx && io && syle::vmx::reflect_host(*ctx, *io);
}

bool vmx_nested_save_exit(struct nested_l1_context *ctx, const struct vmx_nested_vmcs_io *io,
                          const uint32_t *plan_encodings, unsigned plan_count) {
    return ctx && io && syle::vmx::save_exit(*ctx, *io, plan_encodings, plan_count);
}

bool vmx_nested_sync_irq_window(struct nested_l1_context *ctx, const struct vmx_nested_vmcs_io *io,
                                uint64_t vmcs12_primary, bool want) {
    return ctx && io && syle::vmx::sync_irq_window(*ctx, *io, vmcs12_primary, want);
}

bool vmx_nested_preempt_ticks(bool windows_profile, bool timer_enabled, uint64_t timer_deadline,
                              uint32_t timer_shift, void *clock_ctx,
                              bool (*sample_tsc)(void *ctx, uint64_t *tsc_out), uint64_t *ticks_out) {
    return ticks_out && syle::vmx::preempt_ticks(windows_profile, timer_enabled, timer_deadline, timer_shift,
                                                 clock_ctx, sample_tsc, *ticks_out);
}

bool vmx_nested_debug_cr0_exit(uint64_t reason, uint64_t qualification, uint32_t msr) {
    return syle::vmx::debug_cr0_exit(reason, qualification, msr);
}

int vmx_nested_cache_intercept_policy(const struct nvmx *vmcs, uint64_t reason, uint64_t sec) {
    return vmcs ? syle::vmx::cache_intercept_policy(*vmcs, reason, sec) : -1;
}

}  // extern "C"

namespace syle::vmx {

    namespace {

        constexpr unsigned kWinEptPageBudget = 2560u;

        void abort_fatal(const vmx_nested_shadow_ept_io &io) noexcept {
            if (io.fatal_abort)
                io.fatal_abort(io.ctx);
        }

        bool alloc_table_page(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io, uint64_t &hpa_out,
                              uint64_t *&view_out) noexcept {
            if (!io.alloc_page || !io.map_page || !io.wb_page || !io.release_page)
                return false;
            if (st.pages >= kWinEptPageBudget)
                return false;
            const uint64_t p = io.alloc_page(io.ctx);
            if (!p)
                return false;
            if (io.is_forbidden_page && io.is_forbidden_page(io.ctx, p, io.vmcs_page))
                abort_fatal(io);
            uint64_t *v = io.map_page(io.ctx, p);
            if (!v || !io.wb_page(io.ctx, p)) {
                if (!io.release_page(io.ctx, p))
                    abort_fatal(io);
                return false;
            }
            for (unsigned i = 0; i < 512u; ++i)
                v[i] = 0;
            ++st.pages;
            hpa_out = p;
            view_out = v;
            return true;
        }

        void free_level(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io, uint64_t hpa,
                        unsigned level) noexcept {
            if (level) {
                uint64_t *t = io.map_page ? io.map_page(io.ctx, hpa) : nullptr;
                if (!t) {
                    abort_fatal(io);
                    return;
                }
                for (unsigned i = 0; i < 512u; ++i) {
                    if (t[i]) {
                        free_level(st, io, t[i] & ~UINT64_C(4095), level - 1u);
                        t[i] = 0;
                    }
                }
            }
            if (!st.pages || !io.release_page || !io.release_page(io.ctx, hpa)) {
                abort_fatal(io);
                return;
            }
            --st.pages;
        }

    }  // namespace

    bool win_ept_init(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io) noexcept {
        uint64_t root_hpa = 0;
        uint64_t *root_view = nullptr;
        if (!alloc_table_page(st, io, root_hpa, root_view))
            return false;
        st.root_hpa = root_hpa;
        st.eptp = root_hpa | 0x1eu;
        return true;
    }

    bool win_ept_reset(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io) noexcept {
        if (!st.root_hpa)
            return true;
        uint64_t *root = io.map_page ? io.map_page(io.ctx, st.root_hpa) : nullptr;
        if (!root) {
            abort_fatal(io);
            return false;
        }
        for (unsigned i = 0; i < 512u; ++i) {
            if (root[i]) {
                free_level(st, io, root[i] & ~UINT64_C(4095), 2u);
                root[i] = 0;
            }
        }
        return io.flush_ept && io.flush_ept(io.ctx, st.eptp);
    }

    void win_ept_drop(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io) noexcept {
        if (!st.root_hpa)
            return;
        if (!io.flush_ept || !io.flush_ept(io.ctx, st.eptp))
            abort_fatal(io);
        free_level(st, io, st.root_hpa, 3u);
        if (st.pages)
            abort_fatal(io);
        st.root_hpa = 0;
        st.eptp = 0;
    }

    bool windows_wb_ram(const vmx_nested_shadow_ept_io &io, const nested_ept_result &r) noexcept {
        if (!io.ram_page)
            return false;
        uint64_t hpa = 0;
        const uint64_t *view = nullptr;
        uint8_t perms = 0;
        return r.leaf_type == 6u && io.ram_page(io.ctx, r.l1_gpa, 1u, &hpa, &view, &perms) && hpa == r.hpa &&
               !(r.effective02 & ~perms);
    }

    bool win_ept_fill_2m(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io, uint64_t eptp12,
                         unsigned physical_bits, uint64_t base, const nested_ept_result &r) noexcept {
        if (!st.root_hpa || !io.map_page || !io.ram_page || !windows_wb_ram(io, r))
            return false;
        uint64_t *table = io.map_page(io.ctx, st.root_hpa);
        if (!table)
            return false;
        for (unsigned depth = 0; depth < 3u; ++depth) {
            const unsigned idx = static_cast<unsigned>((base >> (39u - 9u * depth)) & 511u);
            if (!table[idx]) {
                uint64_t child_hpa = 0;
                uint64_t *child_view = nullptr;
                if (!alloc_table_page(st, io, child_hpa, child_view))
                    return false;
                table[idx] = child_hpa | 7u;
                table = child_view;
            } else {
                table = io.map_page(io.ctx, table[idx] & ~UINT64_C(4095));
                if (!table)
                    return false;
            }
        }
        const unsigned leaf_idx = static_cast<unsigned>((base >> 12) & 511u);
        const uint64_t flags = (static_cast<uint64_t>(r.leaf_type) << 3) | (r.ignore_pat ? 0x40u : 0u);
        const uint64_t entry = r.hpa | r.effective02 | flags;
        if (table[leaf_idx]) {
            table[leaf_idx] = entry;
            return io.flush_ept && io.flush_ept(io.ctx, st.eptp);
        }
        table[leaf_idx] = entry;
        /* Pre-populate valid WB RAM siblings in the same 2 MiB PT page. */
        const nested_ept_policy policy{physical_bits, true, true};
        const uint64_t region = base & ~UINT64_C(0x1fffff);
        for (unsigned i = 0; i < 512u; ++i) {
            if (table[i])
                continue;
            const uint64_t g = region + (static_cast<uint64_t>(i) << 12);
            const nested_ept_result s =
                nested_ept_walk_memory_classified(eptp12, g, 1u, io.ram_page, io.ctx, &policy);
            if (s.status == NESTED_EPT_OK && s.leaf_resolved && windows_wb_ram(io, s)) {
                const uint64_t sf = (static_cast<uint64_t>(s.leaf_type) << 3) | (s.ignore_pat ? 0x40u : 0u);
                table[i] = s.hpa | s.effective02 | sf;
            }
        }
        return true;
    }

}  // namespace syle::vmx

extern "C" {

bool vmx_nested_win_ept_init(struct vmx_nested_win_ept_state *st, const struct vmx_nested_shadow_ept_io *io) {
    return st && io && syle::vmx::win_ept_init(*st, *io);
}

bool vmx_nested_win_ept_reset(struct vmx_nested_win_ept_state *st, const struct vmx_nested_shadow_ept_io *io) {
    return st && io && syle::vmx::win_ept_reset(*st, *io);
}

void vmx_nested_win_ept_drop(struct vmx_nested_win_ept_state *st, const struct vmx_nested_shadow_ept_io *io) {
    if (st && io)
        syle::vmx::win_ept_drop(*st, *io);
}

bool vmx_nested_windows_wb_ram(const struct vmx_nested_shadow_ept_io *io, const struct nested_ept_result *r) {
    return io && r && syle::vmx::windows_wb_ram(*io, *r);
}

bool vmx_nested_win_ept_fill_2m(struct vmx_nested_win_ept_state *st, const struct vmx_nested_shadow_ept_io *io,
                                uint64_t eptp12, unsigned physical_bits, uint64_t base,
                                const struct nested_ept_result *r) {
    return st && io && r && syle::vmx::win_ept_fill_2m(*st, *io, eptp12, physical_bits, base, *r);
}

}  // extern "C"

namespace syle::vmx {

    namespace {


        bool load_next_vmcs(const vmx_nested_insn_io &io, nvmx *parked, uint64_t page, uint32_t revision) noexcept {
            if (revision != NVMX_REVISION)
                return false;
            const nvmx previous = *io.vmcs;
            if (parked) {
                *io.vmcs = *parked;
            } else {
                for (unsigned i = 0; i < io.parked_count; ++i) {
                    if (!io.parked_vmcs[i].active) {
                        parked = &io.parked_vmcs[i];
                        break;
                    }
                }
                if (!parked)
                    return false;
                nvmx fresh{};
                fresh.root = true;
                fresh.on_region = previous.on_region;
                fresh.physical_bits = previous.physical_bits;
                fresh.vmcs_region = NVMX_NONE;
                fresh.current = NVMX_NONE;
                *io.vmcs = fresh;
                if (!vmx_nested_bind_cleared_region(io.vmcs, page, false, io.ctx, io.read_ram)) {
                    *io.vmcs = previous;
                    return false;
                }
            }
            *parked = previous;
            if (io.execution) {
                vmx_nested_glue_drop_cpu(io.execution);
                vmx_nested_glue_drop_ept(io.execution);
            }
            return true;
        }

        bool handle_invvpid(const vmx_nested_insn_io &io, const nested_operand &op, uint64_t gpa,
                            const uint64_t regs[16], uint64_t flags, nvmx_result &out) noexcept {
            if (!io.caps.windows_profile)
                return false;
            uint64_t second = 0;
            if (op.ea > UINT64_MAX - 15u || !io.translate_gva(io.ctx, op.ea + 15u, false, &second))
                return false;
            uint8_t descriptor[16]{};
            unsigned first = 4096u - static_cast<unsigned>(op.ea & 4095u);
            if (first > 16u)
                first = 16u;
            if (!io.read_ram(io.ctx, gpa, descriptor, first) ||
                (first < 16u &&
                 !io.read_ram(io.ctx, second - (15u - first), descriptor + first, 16u - first)))
                return false;
            uint64_t id = 0, linear = 0;
            __builtin_memcpy(&id, descriptor, 8);
            __builtin_memcpy(&linear, descriptor + 8, 8);
            const uint64_t type = regs[op.regB];
            const bool valid =
                type <= 3u && !(id >> 16) && (type == 2u || id != 0u) && (type != 0u || is_canonical(linear));
            /* VMCS02 runs with VPID disabled; its exit already flushed all L2 linear translations. */
            out = nvmx_invept_result(io.vmcs, valid, flags);
            return true;
        }

        bool handle_invept(const vmx_nested_insn_io &io, const nested_operand &op, uint64_t gpa,
                           const uint64_t regs[16], uint64_t flags, nvmx_result &out) noexcept {
            uint64_t descriptor[2]{};
            if (!io.read_ram(io.ctx, gpa, descriptor, sizeof(descriptor)))
                return false;
            const uint64_t type = regs[op.regB];
            const enum nested_local_invept_status status =
                nested_local_invept_check_allcontexts(type, descriptor[0], descriptor[1], io.vmcs->physical_bits);
            if (status == NESTED_LOCAL_INVEPT_UNSUPPORTED)
                return false;
            out = nvmx_invept_result(io.vmcs, status == NESTED_LOCAL_INVEPT_OK, flags);
            return true;
        }

    }  // namespace

    bool execute_root_instruction(const vmx_nested_insn_io &io, uint64_t reason, uint64_t rip, uint64_t len,
                                  uint64_t qualification, uint64_t flags) noexcept {
        if (!io.vmcs || !io.vmcs_read || !io.vmcs_write || !io.gpr_read || !io.gpr_write || !io.read_ram ||
            !io.write_ram)
            return false;

        if (io.vmx_ops_counter)
            ++(*io.vmx_ops_counter);
        if (!io.l1_vmxe_active || !io.l1_ia32e || !io.l1_pic_active)
            return false;

        uint8_t bytes[15]{};
        uint64_t regs[16]{};
        nested_operand op{};

        /* Register VMREAD/VMWRITE exits identify both operands in hardware instruction-info. */
        uint64_t info = 0;
        if ((reason == 23u || reason == 25u) && !io.vmcs_read(io.ctx, 0x440eu, &info))
            return false;
        if ((reason == 23u || reason == 25u) && (info & (1u << 10)) && (len == 3u || len == 4u)) {
            uint64_t cs = 0, ar = 0, base = 0;
            if (!io.vmcs_read(io.ctx, 0x0802u, &cs) || (cs & 7u) || !io.vmcs_read(io.ctx, 0x4816u, &ar) ||
                !io.cs_identity || !io.cs_identity(io.ctx, cs, ar) || !io.vmcs_read(io.ctx, 0x6808u, &base) || base ||
                rip > UINT64_MAX - len || !is_canonical(rip + len))
                return false;
            op.op = (reason == 23u) ? NVMX_READ : NVMX_WRITE;
            op.regA = static_cast<uint8_t>((info >> 3) & 15u);
            op.regB = static_cast<uint8_t>((info >> 28) & 15u);
            if (!io.gpr_read(io.ctx, op.regB, &regs[op.regB]) || !io.gpr_read(io.ctx, op.regA, &regs[op.regA]))
                return false;
        } else {
            if (!io.fetch_insn)
                return false;
            for (unsigned i = 0; i < 16u; ++i) {
                if (!io.gpr_read(io.ctx, i, &regs[i]))
                    return false;
            }
            if (!nested_decode_operand(bytes, io.fetch_insn(io.ctx, rip, bytes), rip, regs, reason, &op) ||
                op.length != len)
                return false;
        }

        nvmx_request request{};
        request.op = op.op;
        request.flags = flags;
        uint64_t gpa = 0;
        nvmx_result result{};

        if (op.memory) {
            uint64_t mem_info = 0;
            if (!io.translate_gva || !io.vmcs_read(io.ctx, 0x440eu, &mem_info) ||
                !nested_memory_exit_matches(mem_info, qualification, regs, op.ea) ||
                !io.translate_gva(io.ctx, op.ea, (op.op == NVMX_PTRST || op.op == NVMX_READ), &gpa))
                return false;

            if (op.op == NVMX_INVVPID) {
                if (!handle_invvpid(io, op, gpa, regs, flags, result))
                    return false;
            } else if (op.op == NVMX_INVEPT) {
                if (!handle_invept(io, op, gpa, regs, flags, result))
                    return false;
            } else if (op.op != NVMX_PTRST && op.op != NVMX_READ) {
                if (!io.read_ram(io.ctx, gpa, &request.operand, 8u))
                    return false;
                if (!(request.operand & 4095u) && io.ram_range && io.ram_range(io.ctx, request.operand, 4096u)) {
                    if (io.other_cpu_owns_region && io.other_cpu_owns_region(io.ctx, request.operand))
                        return false;
                    if (!io.read_ram(io.ctx, request.operand, &request.region_revision, 4u))
                        return false;
                    nvmx *parked = vmx_nested_find_parked(io.parked_vmcs, io.parked_count, request.operand);

                    /* VMCLEAR on an inactive page preserves the current VMCS and its VMCS02. */
                    if (op.op == NVMX_CLEAR && io.vmcs->root && (io.vmcs->active || parked) &&
                        request.operand != io.vmcs->current && request.operand != io.vmcs->on_region) {
                        if (parked) {
                            if (!vmx_nested_save_cleared_region(request.operand, parked->fields, io.ctx,
                                                                    io.write_ram))
                                return false;
                            *parked = nvmx{};
                        } else {
                            uint64_t tag = 0;
                            if (!io.read_ram(io.ctx, request.operand + 8u, &tag, sizeof(tag)))
                                return false;
                            if (tag != SYLE_VMX_CLEARED_VMCS12_TAG) {
                                const uint64_t empty[NVMX_FIELDS]{};
                                if (!vmx_nested_save_cleared_region(request.operand, empty, io.ctx, io.write_ram))
                                    return false;
                            }
                        }
                        return io.vmcs_write(io.ctx, 0x6820u, flags & ~UINT64_C(0x8d5)) &&
                               io.vmcs_write(io.ctx, 0x681eu, rip + len);
                    }

                    if (op.op == NVMX_PTRLD && io.vmcs->root && request.operand != io.vmcs->current &&
                        request.operand != io.vmcs->on_region && (io.vmcs->active || parked)) {
                        if (!load_next_vmcs(io, parked, request.operand, request.region_revision))
                            return false;
                    }
                    if (op.op == NVMX_ON && !io.vmcs->root)
                        io.vmcs->on_region = request.operand;
                    if ((op.op == NVMX_CLEAR || op.op == NVMX_PTRLD) && io.vmcs->root && !io.vmcs->active &&
                        request.operand != io.vmcs->on_region &&
                        !vmx_nested_bind_cleared_region(io.vmcs, request.operand, op.op == NVMX_CLEAR, io.ctx,
                                                            io.read_ram))
                        return false;
                } else if (op.op != NVMX_ON) {
                    return false;
                }
            }
        }

        if (op.op == NVMX_WRITE || op.op == NVMX_READ) {
            request.field = regs[op.regB];
            if (op.op == NVMX_WRITE)
                request.value = regs[op.regA];
            if (io.last_field)
                *io.last_field = request.field;
            if (io.caps.windows_profile && !io.caps.pmu_available &&
                ((request.field & ~UINT64_C(1)) == 0x2808u || (request.field & ~UINT64_C(1)) == 0x2c04u))
                request.field = UINT64_MAX;
        }

        if (op.op == NVMX_OFF) {
            for (unsigned i = 0; i < io.parked_count; ++i) {
                if (io.parked_vmcs[i].active)
                    return false;
            }
        }

        if (op.op != NVMX_INVEPT && op.op != NVMX_INVVPID)
            result = nvmx_execute(io.vmcs, request);

        if (io.caps.windows_profile && result.status == NVMX_ENTRY_REQUEST) {
            uint64_t entry = 0, exit_ctrl = 0, guest = 0, host_ctrl = 0, host_cr4 = 0;
            uint64_t required_cr4 = 0, allowed_cr4 = 0, secondary = 0, vpid = 0;
            if (!nvmx_peek(io.vmcs, 0x6c04u, &host_cr4) ||
                !vmx_nested_capability_msr(0x488u, &io.caps, &required_cr4) ||
                !vmx_nested_capability_msr(0x489u, &io.caps, &allowed_cr4))
                return false;
            if (!nvmx_peek(io.vmcs, 0x4012u, &entry) || !nvmx_peek(io.vmcs, 0x400cu, &exit_ctrl) ||
                !nvmx_peek(io.vmcs, 0x2808u, &guest) || !nvmx_peek(io.vmcs, 0x2c04u, &host_ctrl))
                return false;
            if (!nvmx_peek(io.vmcs, 0x401eu, &secondary) || !nvmx_peek(io.vmcs, 0u, &vpid))
                return false;
            if ((secondary & 32u) && !vpid)
                result = nvmx_entry_fail(io.vmcs, 7u, flags);
            else if (((entry & (1u << 13)) || (exit_ctrl & (1u << 12))) && !io.caps.pmu_available)
                result = nvmx_entry_fail(io.vmcs, 7u, flags);
            else if ((host_cr4 & required_cr4) != required_cr4 || (host_cr4 & ~allowed_cr4) ||
                     ((exit_ctrl & (1u << 12)) && !gpm_valid_global(host_ctrl)))
                result = nvmx_entry_fail(io.vmcs, 8u, flags);
            else if ((entry & (1u << 13)) && !gpm_valid_global(guest))
                return nvmx_failed_entry_finish(io.vmcs, 0x80000021u, 0u) && io.execution &&
                       vmx_nested_glue_reflect_host(io.execution);
        }

        if (result.status == NVMX_ENTRY_REQUEST)
            return io.execution && vmx_nested_glue_run_entry(io.execution);

        if (result.status != NVMX_SUCCESS && result.status != NVMX_FAIL_VALID && result.status != NVMX_FAIL_INVALID)
            return false;

        if (result.status == NVMX_SUCCESS) {
            if (op.op == NVMX_CLEAR &&
                !vmx_nested_save_cleared_region(request.operand, io.vmcs->fields, io.ctx, io.write_ram))
                return false;
            if ((op.op == NVMX_OFF || op.op == NVMX_CLEAR) && io.execution)
                vmx_nested_glue_drop_cpu(io.execution);
            if ((op.op == NVMX_INVEPT || op.op == NVMX_OFF || op.op == NVMX_CLEAR) && io.execution)
                vmx_nested_glue_drop_ept(io.execution);
            if (op.op == NVMX_PTRST && !io.write_ram(io.ctx, gpa, &result.value, 8u))
                return false;
            if (op.op == NVMX_READ) {
                if (op.memory) {
                    if (!io.write_ram(io.ctx, gpa, &result.value, 8u))
                        return false;
                } else if (!io.gpr_write(io.ctx, op.regA, result.value)) {
                    return false;
                }
            }
        }
        return io.vmcs_write(io.ctx, 0x6820u, result.flags) && io.vmcs_write(io.ctx, 0x681eu, rip + len);
    }

    bool read_nested_msr(const vmx_nested_insn_io &io, uint32_t msr, uint64_t &value) noexcept {
        if (msr == 0x1d9u) {
            if (!io.vmcs_read || !io.vmcs_read(io.ctx, 0x2802u, &value) || value != 0u)
                return false;
            return true;
        }
        if (msr == 0x277u)
            return io.vmcs_read && io.vmcs_read(io.ctx, 0x2804u, &value);
        return vmx_nested_capability_msr(msr, &io.caps, &value);
    }

}  // namespace syle::vmx

extern "C" {

bool vmx_nested_execute_root_insn(const struct vmx_nested_insn_io *io, uint64_t reason, uint64_t rip, uint64_t len,
                                  uint64_t qualification, uint64_t flags) {
    return io && syle::vmx::execute_root_instruction(*io, reason, rip, len, qualification, flags);
}

bool vmx_nested_read_msr_value(const struct vmx_nested_insn_io *io, uint32_t msr, uint64_t *value) {
    return io && value && syle::vmx::read_nested_msr(*io, msr, *value);
}

}  // extern "C"

namespace syle::vmx {

    namespace {

        bool retire_vmcs_state(uint64_t flags, uint64_t blocking, uint64_t next_rip, bool &failed, bool &busy,
                               void *ctx, bool (*wr)(void *, uint32_t, uint64_t)) noexcept {
            if (failed || !busy || !wr)
                return false;
            if ((flags & UINT64_C(0x10000)) && (!wr(ctx, 0x6820u, flags & ~UINT64_C(0x10000)) || failed || !busy))
                return false;
            if ((blocking & 3u) && (!wr(ctx, 0x4824u, blocking & ~UINT64_C(3)) || failed || !busy))
                return false;
            return wr(ctx, 0x681eu, next_rip) && !failed && busy;
        }

    }  // namespace

    bool nested_emulate_rdtsc(const nvmx &vmcs12, uint64_t tsc_origin, uint64_t gpr[15],
                              const vmx_nested_rdtsc_io &io, vmx_nested_rdtsc_result *out) noexcept {
        if (!gpr || !io.rd || !io.wr || !io.sample_tsc)
            return false;
        uint64_t primary = 0, len = 0, rip = 0, flags = 0, cs = 0, cr4 = 0, offset = 0, sample_tsc = 0;
        if (!nvmx_peek(&vmcs12, 0x4002u, &primary) || !io.rd(io.ctx, 0x440cu, &len) || len != 2u ||
            !io.rd(io.ctx, 0x681eu, &rip) || !io.rd(io.ctx, 0x6820u, &flags) || !io.rd(io.ctx, 0x0802u, &cs) ||
            !io.rd(io.ctx, 0x6804u, &cr4) || ((cs & 3u) && (cr4 & 4u)) || !io.sample_tsc(io.ctx, &sample_tsc))
            return false;
        if ((primary & kL2TscOffsetBit) && !nvmx_peek(&vmcs12, 0x2010u, &offset))
            return false;
        const uint64_t value = sample_tsc - tsc_origin + offset;
        if (!io.wr(io.ctx, 0x681eu, rip + len) || !io.wr(io.ctx, 0x6820u, flags & ~UINT64_C(0x10000)))
            return false;
        gpr[0] = static_cast<uint32_t>(value);
        gpr[3] = value >> 32;
        if (out) {
            out->sample_tsc = sample_tsc;
            out->offset = offset;
            out->value = value;
            out->cs = cs;
        }
        return true;
    }

    uint32_t nested_compute_tsc_sequence(const nvmx &vmcs12, uint32_t verified_sequence, bool sequence_valid,
                                         uint64_t vmx_multiplier, uint64_t vmx_offset, uint64_t tsc_origin,
                                         uint64_t host_primary_caps, uint64_t host_secondary_caps,
                                         uint64_t &offset_out) noexcept {
        uint64_t primary = 0, l1_offset = 0;
        if (!sequence_valid || !vmx_multiplier || (host_primary_caps & kL2RdtscExitBit) ||
            !(host_primary_caps & (static_cast<uint64_t>(kL2TscOffsetBit) << 32)) ||
            !(host_secondary_caps & (static_cast<uint64_t>(kL2TscScaleBit) << 32)) ||
            !nvmx_peek(&vmcs12, 0x4002u, &primary) || (primary & kL2RdtscExitBit))
            return 0u;
        if ((primary & kL2TscOffsetBit) && !nvmx_peek(&vmcs12, 0x2010u, &l1_offset))
            return 0u;
        offset_out = vmx_offset - tsc_origin + l1_offset;
        return verified_sequence;
    }

    bool nested_revalidate_tsc_scaling(uint32_t &entry_tsc_sequence, bool sequence_valid, const uint32_t *plan_fields,
                                       unsigned plan_count, uint64_t *cpu_fields, void *ctx,
                                       bool (*write_field)(void *ctx, uint32_t field, uint64_t value)) noexcept {
        if (!entry_tsc_sequence || sequence_valid)
            return true;
        if (!plan_fields || !cpu_fields || !write_field)
            return false;
        const auto updated = [](uint32_t field, uint64_t value) noexcept {
            if (field == 0x4002u)
                return (value & ~static_cast<uint64_t>(kL2TscOffsetBit)) | kL2RdtscExitBit;
            return value & ~static_cast<uint64_t>(kL2TscScaleBit);
        };
        for (unsigned i = 0; i < plan_count; ++i) {
            const uint32_t field = plan_fields[i];
            if ((field == 0x4002u || field == 0x401eu) && !write_field(ctx, field, updated(field, cpu_fields[i])))
                return false;
        }
        for (unsigned i = 0; i < plan_count; ++i) {
            const uint32_t field = plan_fields[i];
            if (field == 0x4002u || field == 0x401eu)
                cpu_fields[i] = updated(field, cpu_fields[i]);
        }
        entry_tsc_sequence = 0u;
        return true;
    }

    int nested_cache_intercept(uint64_t reason, uint64_t sec_ctrl, bool primary_ok, uint64_t primary_ctrl) noexcept {
        if (reason != 54u)
            return 0;
        if (!primary_ok)
            return -1;
        return ((primary_ctrl & (UINT64_C(1) << 31)) && (sec_ctrl & (UINT64_C(1) << 6))) ? 1 : 0;
    }

    bool nested_cache_complete(bool &cache_failed, bool &cache_busy, uint64_t next_rip, uint64_t flags,
                               uint64_t blocking, bool ordering_only, const vmx_nested_cache_io &io) noexcept {
        if (cache_busy) {
            cache_failed = true;
            return false;
        }
        if (cache_failed || !io.wr)
            return false;
        cache_busy = true;
        bool attempted = false;
        bool ok = false;
        if (ordering_only) {
            ok = io.ordering_barrier && io.ordering_barrier(io.ctx) && !cache_failed && cache_busy;
            if (ok)
                ok = retire_vmcs_state(flags, blocking, next_rip, cache_failed, cache_busy, io.ctx, io.wr) &&
                     io.reentry_event && io.reentry_event(io.ctx) && !cache_failed && cache_busy;
        } else {
            ok = io.cache_maintain && io.cache_maintain(io.ctx, &attempted) && !cache_failed && cache_busy;
            if (ok)
                ok = io.wr(io.ctx, 0x681eu, next_rip) && !cache_failed && cache_busy &&
                     io.wr(io.ctx, 0x4016u, 0u) && !cache_failed && cache_busy;
        }
        cache_busy = false;
        if (!ok)
            cache_failed = true;
        return ok;
    }

}  // namespace syle::vmx

extern "C" bool vmx_nested_emulate_rdtsc(const struct nvmx *vmcs12, uint64_t tsc_origin, uint64_t gpr[15],
                                         const struct vmx_nested_rdtsc_io *io, struct vmx_nested_rdtsc_result *out) {
    return (vmcs12 && io) ? syle::vmx::nested_emulate_rdtsc(*vmcs12, tsc_origin, gpr, *io, out) : false;
}

extern "C" uint32_t vmx_nested_compute_tsc_sequence(const struct nvmx *vmcs12, uint32_t verified_sequence,
                                                    bool sequence_valid, uint64_t vmx_multiplier, uint64_t vmx_offset,
                                                    uint64_t tsc_origin, uint64_t host_primary_caps,
                                                    uint64_t host_secondary_caps, uint64_t *offset_out) {
    if (!vmcs12 || !offset_out)
        return 0u;
    return syle::vmx::nested_compute_tsc_sequence(*vmcs12, verified_sequence, sequence_valid, vmx_multiplier,
                                                  vmx_offset, tsc_origin, host_primary_caps, host_secondary_caps,
                                                  *offset_out);
}

extern "C" bool vmx_nested_revalidate_tsc_scaling(uint32_t *entry_tsc_sequence, bool sequence_valid,
                                                  const uint32_t *plan_fields, unsigned plan_count,
                                                  uint64_t *cpu_fields, void *ctx,
                                                  bool (*write_field)(void *ctx, uint32_t field, uint64_t value)) {
    return entry_tsc_sequence ? syle::vmx::nested_revalidate_tsc_scaling(*entry_tsc_sequence, sequence_valid,
                                                                         plan_fields, plan_count, cpu_fields, ctx,
                                                                         write_field)
                              : false;
}

extern "C" int vmx_nested_cache_intercept(uint64_t reason, uint64_t sec_ctrl, bool primary_ok, uint64_t primary_ctrl) {
    return syle::vmx::nested_cache_intercept(reason, sec_ctrl, primary_ok, primary_ctrl);
}

extern "C" bool vmx_nested_cache_complete(bool *cache_failed, bool *cache_busy, uint64_t next_rip, uint64_t flags,
                                          uint64_t blocking, bool ordering_only, const struct vmx_nested_cache_io *io) {
    return (cache_failed && cache_busy && io)
               ? syle::vmx::nested_cache_complete(*cache_failed, *cache_busy, next_rip, flags, blocking, ordering_only,
                                                  *io)
               : false;
}

namespace {
[[noreturn]] void glue_fatal(const vmx_nested_glue *g){
 g->io->fatal();
 __builtin_trap();
}

static syle::hvcpu *nested_hvcpu(const vmx_nested_glue *g,const nested_l1_context *ctx){
 if(!g||!g->hv_cpus||!g->cpus||!ctx||ctx<g->cpus)return nullptr;
 const auto idx=static_cast<unsigned>(ctx-g->cpus);
 if(idx>=g->cpu_count)return nullptr;
 return static_cast<syle::hvcpu *>(g->hv_cpus[idx]);
}

static void nested_drop_cpu(const vmx_nested_glue *g){
 struct nested_l1_context *ctx=(*g->current);
 if(auto *hc=nested_hvcpu(g,ctx))(void)hc->drain_nested_l2();
 if(ctx->cpu.page&&(!g->io->clear_vmcs(ctx->cpu.page)||
    !g->io->release_page(0,ctx->cpu.page)))glue_fatal(g);
 ctx->cpu={};
 ctx->composed_budget.vmcs=0;
}
struct shadow_ctx {
 const vmx_nested_glue *g;
 nested_l1_context *cpu;
};
static uint64_t shadow_alloc_cb(void *c){return static_cast<const shadow_ctx *>(c)->g->io->alloc_page(nullptr);}
static bool shadow_forbid_cb(void *c,uint64_t p,uint64_t vmcs_page){
 const auto *g=static_cast<const shadow_ctx *>(c)->g;
 return p==vmcs_page||p==g->vmxon_page||p==g->host_vmcs||g->io->owns_page(p);
}
static uint64_t *shadow_map_cb(void *c,uint64_t hpa){
 return static_cast<uint64_t *>(static_cast<const shadow_ctx *>(c)->g->io->map_page(nullptr,hpa));
}
static bool shadow_wb_cb(void *c,uint64_t hpa){return static_cast<const shadow_ctx *>(c)->g->io->writeback_page(nullptr,hpa);}
static bool shadow_release_cb(void *c,uint64_t hpa){return static_cast<const shadow_ctx *>(c)->g->io->release_page(nullptr,hpa);}
static bool shadow_flush_cb(void *c,uint64_t eptp){
 const auto *s=static_cast<const shadow_ctx *>(c);
 return s->g->io->sparse.flush(&s->cpu->composed_budget,eptp);
}
static bool shadow_ram_cb(void *c,uint64_t gpa,uint8_t access,uint64_t *hpa,const uint64_t **view,uint8_t *perms){
 return static_cast<const shadow_ctx *>(c)->g->io->ram_page(nullptr,gpa,access,hpa,view,perms);
}
static void shadow_fatal_cb(void *c){glue_fatal(static_cast<const shadow_ctx *>(c)->g);}
static vmx_nested_shadow_ept_io make_shadow_io(shadow_ctx *s){
 vmx_nested_shadow_ept_io io{};
 io.ctx=s;io.vmcs_page=s->cpu?s->cpu->cpu.page:0;
 io.alloc_page=shadow_alloc_cb;io.is_forbidden_page=shadow_forbid_cb;
 io.map_page=shadow_map_cb;io.wb_page=shadow_wb_cb;io.release_page=shadow_release_cb;
 io.flush_ept=shadow_flush_cb;io.ram_page=shadow_ram_cb;io.fatal_abort=shadow_fatal_cb;
 return io;
}
static void publish_shadow(nested_l1_context *ctx,const vmx_nested_win_ept_state &st){
 ctx->win_ept.root_hpa=st.root_hpa;ctx->win_ept.eptp=st.eptp;ctx->win_ept.pages=st.pages;
}
static bool nested_win_ept_init(const vmx_nested_glue *g,nested_l1_context *ctx){
 vmx_nested_win_ept_state st{ctx->win_ept.root_hpa,ctx->win_ept.eptp,ctx->win_ept.pages};
 shadow_ctx s{g,ctx};
 const auto io=make_shadow_io(&s);
 const bool ok=vmx_nested_win_ept_init(&st,&io);
 publish_shadow(ctx,st);
 return ok;
}
static bool nested_win_ept_fill_2m(const vmx_nested_glue *g,nested_l1_context *ctx,uint64_t base,
                                   const nested_ept_result *r){
 vmx_nested_win_ept_state st{ctx->win_ept.root_hpa,ctx->win_ept.eptp,ctx->win_ept.pages};
 shadow_ctx s{g,ctx};
 const auto io=make_shadow_io(&s);
 const bool ok=vmx_nested_win_ept_fill_2m(&st,&io,ctx->entry.eptp12,ctx->vmcs.physical_bits,base,r);
 publish_shadow(ctx,st);
 return ok;
}
static void nested_drop_ept(const vmx_nested_glue *g){
 auto *ctx=*g->current;
 if(g->shadow_large){
  if(ctx->win_ept.root_hpa){
   vmx_nested_win_ept_state st{ctx->win_ept.root_hpa,ctx->win_ept.eptp,ctx->win_ept.pages};
   shadow_ctx s{g,ctx};
   const auto io=make_shadow_io(&s);
   vmx_nested_win_ept_drop(&st,&io);
   publish_shadow(ctx,st);
  }
 }else{
  if(ctx->composed.root&&!nested_ept_sparse_destroy(&ctx->composed))glue_fatal(g);
  if(ctx->composed_budget.pages)glue_fatal(g);
 }
 ctx->composed_source=0;
}

static void cr_mismatch_cb(void *,uint64_t cr0,uint64_t cr3,uint64_t cr4,
                           uint64_t cur0,uint64_t cur3,uint64_t cur4){
 syle::diag::direct();
 log_text("NESTED.host_cr_mismatch cr0=");log_hex(cr0);log_text(" cr3=");log_hex(cr3);
 log_text(" cr4=");log_hex(cr4);log_text(" current_cr0=");log_hex(cur0);
 log_text(" current_cr3=");log_hex(cur3);log_text(" current_cr4=");log_hex(cur4);
 log_text("\n");
}
static uint64_t *plan_slot(const shadow_ctx *s,uint32_t field){
 for(unsigned i=0;i<s->g->plan->count;++i)
  if(s->g->plan->fields[i].encoding==field)return &s->cpu->cpu.fields[i];
 return nullptr;
}
static bool irq_win_read_cb(void *c,uint32_t field,uint64_t *out){
 auto *slot=plan_slot(static_cast<const shadow_ctx *>(c),field);
 if(!slot)return false;
 *out=*slot;return true;
}
static bool irq_win_write_cb(void *c,uint32_t field,uint64_t value){
 const auto *s=static_cast<const shadow_ctx *>(c);
 auto *slot=plan_slot(s,field);
 if(!slot||!s->g->io->wr(field,value))return false;
 *slot=value;return true;
}
static bool nested_sync_irq_window_direct(const vmx_nested_glue *g,nested_l1_context *ctx,
                                          uint64_t vmcs12_primary,bool want){
 shadow_ctx s{g,ctx};
 vmx_nested_vmcs_io io{};
 io.ctx=&s;io.vmcs_read=irq_win_read_cb;io.vmcs_write=irq_win_write_cb;
 return vmx_nested_sync_irq_window(ctx,&io,vmcs12_primary,want);
}

static bool rd_cb(void *c,uint32_t f,uint64_t *v){return static_cast<const vmx_nested_glue *>(c)->io->rd(f,v);}
static bool wr_cb(void *c,uint32_t f,uint64_t v){return static_cast<const vmx_nested_glue *>(c)->io->wr(f,v);}
static bool batch_cb(void *c,nested_vmcs_batch *b,bool w){return static_cast<const vmx_nested_glue *>(c)->io->batch(b,w);}
static vmx_nested_vmcs_io vmcs_io(vmx_nested_glue const *g,nested_l1_context *ctx){
 vmx_nested_vmcs_io io{};
 io.ctx=const_cast<vmx_nested_glue *>(g);
 io.vmcs_read=rd_cb;io.vmcs_write=wr_cb;io.batch_exec=batch_cb;io.on_cr_mismatch=cr_mismatch_cb;
 if(g->switched_pmu){
  io.windows_profile=true;
  io.switchable_cr4=ctx->l1_native->extra_cr4;
  io.pmu_global_out=&ctx->l1_native->pmu.global;
 }
 return io;
}
static bool nested_reflect_host(const vmx_nested_glue *g){
 auto *ctx=*g->current;
 const auto io=vmcs_io(g,ctx);
 return vmx_nested_reflect_host(ctx,&io);
}
static bool nested_save_exit(const vmx_nested_glue *g){
 auto *ctx=*g->current;
 const auto io=vmcs_io(g,ctx);
 uint32_t encodings[LVP_MAX_FIELDS];
 const unsigned count=g->plan->count;
 if(count>LVP_MAX_FIELDS)return false;
 for(unsigned i=0;i<count;++i)encodings[i]=g->plan->fields[i].encoding;
 return vmx_nested_save_exit(ctx,&io,encodings,count);
}
static bool nested_reentry_event(const vmx_nested_glue *g,nested_l1_context *ctx){
 const auto io=vmcs_io(g,ctx);
 return vmx_nested_reentry_event(ctx,&io);
}
static bool nested_rdtsc(const vmx_nested_glue *g){
 auto *ctx=*g->current;
 vmx_nested_rdtsc_io io{const_cast<vmx_nested_glue *>(g),rd_cb,wr_cb,g->io->rdtsc_sample};
 vmx_nested_rdtsc_result res{};
 if(!vmx_nested_emulate_rdtsc(&ctx->vmcs,g->tsc_origin,ctx->l1_native->gpr,&io,&res))return false;
 if(g->io->clock_trace)g->io->clock_trace(ctx,&res);
 return true;
}
static bool nested_preempt_ticks(const vmx_nested_glue *g,const nested_l1_context *ctx,uint64_t *ticks){
 bool enabled=false;
 uint64_t deadline=0;
#ifdef SYLE_NESTED_VMX_TIMER
 enabled=g->virtual_timer&&ctx->entry.timer_enabled;
 deadline=ctx->entry.timer_deadline;
#else
 (void)ctx;
#endif
 return vmx_nested_preempt_ticks(g->shadow_large,enabled,deadline,g->timer_shift,nullptr,g->io->clock_sample,ticks);
}
#ifdef SYLE_L2_TSC_SCALING
#define L2_TSC_OFFSET (1u<<3)
#define L2_RDTSC_EXIT (1u<<12)
#define L2_TSC_SCALE (1u<<25)

/* VMCS12 TSC offset stays in 10 MHz units. Only VMCS02 gets the hardware
 * transform. A new or invalid reference epoch falls back to trapped reads. */
static uint32_t nested_tsc_sequence(const vmx_nested_glue *g,struct nested_l1_context *ctx,uint64_t *offset,uint64_t *multiplier){
 uint64_t vmx_offset;
 const uint32_t sequence=g->io->tsc_parameters(multiplier,&vmx_offset);
 return vmx_nested_compute_tsc_sequence(&ctx->vmcs,sequence,g->io->sequence_valid(sequence),
                                        *multiplier,vmx_offset,g->tsc_origin,
                                        g->primary_caps,g->secondary_caps,offset);
}

static bool nested_tsc_batch_add_cb(void *c,uint32_t field,uint64_t value){
 return vmx_nested_batch_add((struct nested_vmcs_batch*)c,field,value);
}

static bool nested_tsc_revalidate(const vmx_nested_glue *g,struct nested_l1_context *ctx){
 if(!ctx->entry.tsc_sequence||g->io->sequence_valid(ctx->entry.tsc_sequence))return true;
 struct nested_vmcs_batch batch{};
 uint32_t plan_fields[SYLE_VMX_NESTED_MAX_FIELDS];
 uint64_t staged_fields[SYLE_VMX_NESTED_MAX_FIELDS];
 uint32_t staged_sequence=ctx->entry.tsc_sequence;
 const unsigned count=g->plan->count;
 if(count>SYLE_VMX_NESTED_MAX_FIELDS)return false;
 for(unsigned i=0;i<count;i++){
  plan_fields[i]=g->plan->fields[i].encoding;
  staged_fields[i]=ctx->cpu.fields[i];
 }
 if(!vmx_nested_revalidate_tsc_scaling(&staged_sequence,false,plan_fields,count,
                                       staged_fields,&batch,nested_tsc_batch_add_cb)||
    !g->io->batch(&batch,true))return false;
 for(unsigned i=0;i<count;i++)ctx->cpu.fields[i]=staged_fields[i];
 ctx->entry.tsc_sequence=staged_sequence;
 return true;
}
#endif

static int nested_cache_intercept(struct nested_l1_context *ctx){
 uint64_t primary=0;
 bool ok=ctx->entry.reason==54?nvmx_peek(&ctx->vmcs,0x4002,&primary):true;
 return vmx_nested_cache_intercept(ctx->entry.reason,ctx->entry.sec,ok,primary);
}

static bool nested_execute_slice(const vmx_nested_glue *g);
static bool nested_run_entry(const vmx_nested_glue *g){
 if(!g->io->can_enter()||g->plan->count>LVP_MAX_FIELDS)return false;
 struct nested_l1_context *ctx=(*g->current);
 if(ctx->cache.failed||ctx->cache.busy){ctx->cache.failed=true;return false;}
 ctx->entry={};
 if(!nvmx_peek(&ctx->vmcs,0x6800,&ctx->entry.guest_cr0)||
    !nvmx_peek(&ctx->vmcs,0x6802,&ctx->entry.guest_cr3)||
    !nvmx_peek(&ctx->vmcs,0x6804,&ctx->entry.guest_cr4)||
    !nvmx_peek(&ctx->vmcs,0x201a,&ctx->entry.eptp12)||
    !nvmx_peek(&ctx->vmcs,0x4014,&ctx->entry.entry_count)||
    !nvmx_peek(&ctx->vmcs,0x4010,&ctx->entry.exit_count)||
    !nvmx_peek(&ctx->vmcs,0x400e,&ctx->entry.store_count))return false;
 uint64_t en,secondary,event,flags,rip,link;
 if(!nvmx_peek(&ctx->vmcs,0x4012,&en)||!nvmx_peek(&ctx->vmcs,0x401e,&secondary)||
    !nvmx_peek(&ctx->vmcs,0x4016,&event)||!nvmx_peek(&ctx->vmcs,0x6820,&flags)||
    !nvmx_peek(&ctx->vmcs,0x681e,&rip)||!nvmx_peek(&ctx->vmcs,0x2800,&link))return false;
 ctx->entry.en=en;ctx->entry.sec=secondary;ctx->entry.event=event;ctx->entry.rip=rip;ctx->entry.link=link;
 ctx->entry.stage=1;
 if((event&0x800007ffu)==0x80000030u){
  ctx->irq0_cost.pending=true;ctx->irq0_cost.eoi=false;
  ctx->irq0_cost.begin=(*g->reference);ctx->irq0_cost.ops_begin=ctx->irq0_cost.vmx_ops;
 }
 /* The virtual controls omit LOAD_EFER. For IA-32e entry, inherit
  * L1's guest EFER and set LME/LMA in the L0-owned VMCS02. */
 const uint64_t extra_cr4=g->switched_pmu?ctx->l1_native->extra_cr4:0;
 const uint32_t ia32e_entry=1u<<9;
 bool long_mode=(en&ia32e_entry)!=0;
 bool unrestricted=false;
 unrestricted=g->smp&&(secondary&128)&&(g->secondary_caps&(UINT64_C(1)<<39));
 uint64_t cs_ar,dr7,debugctl;
 if(!nvmx_peek(&ctx->vmcs,0x4816,&cs_ar)||!nvmx_peek(&ctx->vmcs,0x681a,&dr7)||
    !nvmx_peek(&ctx->vmcs,0x2802,&debugctl))return false;
 if(debugctl||(dr7&~UINT64_C(0x400))){
  log_text("NESTED.entry_debug dr7=");log_hex(dr7);log_text(" debugctl=");log_hex(debugctl);log_text("\n");return false;
 }
 if(long_mode){
  uint64_t code=cs_ar&0x16098;
  /* IA-32e is enabled before the AP's far jump to a 64-bit CS, and 64-bit
   * OSes also run 32-bit compatibility-mode user segments. */
  bool compatibility=(code==0x4098||(unrestricted&&code==0x98))&&rip<=UINT32_MAX;
  if((code!=0x2098&&!compatibility)||(flags&(1u<<17)))return false;
 }
 /* Long-mode fetches remain constrained by guest paging and EPT02. */
 if(long_mode){
  if(((rip>>47)!=0&&(rip>>47)!=0x1ffff)||
     (ctx->entry.guest_cr0&~UINT64_C(0x5000e))!=0x80000031||
     (ctx->entry.guest_cr4&~(UINT64_C(0x6d8)|g->extra_cr4_mask|extra_cr4))!=0x2020)return false;
 }else if(unrestricted){
  /* An AP enters at its SIPI vector and may run 16-bit or protected-mode
   * trampoline code before switching to IA-32e. EPT02 still owns every
   * instruction fetch and guest page-table walk. */
  if(rip>UINT32_MAX||(ctx->entry.guest_cr0&~UINT64_C(0xe005003f))||
     (ctx->entry.guest_cr4&~(UINT64_C(0x26f8)|g->extra_cr4_mask|extra_cr4))||!(ctx->entry.guest_cr4&0x2000))return false;
 }else if(rip>=4096||ctx->entry.guest_cr0!=0x80000031||ctx->entry.guest_cr4!=0x2011)return false;
 uint32_t entry_allowed=4u|ia32e_entry;
 if(g->virtual_vpid)secondary&=~UINT64_C(32); /* VMCS12 VPID is virtual. */
 if(g->switched_pmu&&ctx->l1_native->pmu_available)entry_allowed|=1u<<13;
 if((en&~entry_allowed)||secondary!=(unrestricted?130u:2u)||!vmx_nested_event_valid(event)||link!=UINT64_MAX||
    (ctx->entry.guest_cr3&4095)||(ctx->entry.guest_cr3>>ctx->vmcs.physical_bits)||
    (ctx->entry.eptp12&4095)!=0x1e||(ctx->entry.eptp12>>ctx->vmcs.physical_bits)||
    ctx->entry.entry_count||ctx->entry.exit_count||ctx->entry.store_count)return false;
 static const uint32_t host_fields[]={
  0xc00,0xc02,0xc04,0xc06,0xc08,0xc0a,0xc0c,0x4c00,0x2c00,0x2c02,
  0x6c00,0x6c02,0x6c04,0x6c06,0x6c08,0x6c0a,0x6c0c,0x6c0e,0x6c10,0x6c12,0x6c14,0x6c16};
 uint64_t inherited_pat=0;
 if(g->io->pat_valid&&(!g->io->rd(0x2804,&inherited_pat)||!g->io->pat_valid(inherited_pat)))return false;
 uint64_t host_values[sizeof host_fields/sizeof *host_fields];
 bool fresh=!ctx->cpu.page,loaded=false;
 nested_vmcs_batch batch{};
#ifdef SYLE_L2_TSC_SCALING
 uint64_t tsc_offset=0,multiplier=0;
#endif
 ctx->entry.stage=2;
 if(ctx->composed_source!=ctx->entry.eptp12)nested_drop_ept(g);
 if(fresh){
  for(unsigned i=0;i<sizeof host_fields/sizeof *host_fields;i++)
   if(!g->io->rd(host_fields[i],&host_values[i]))return false;
  uint64_t page=g->io->alloc_page(0);
  if(!page)return false;
  if(page==g->host_vmcs||page==g->vmxon_page||g->io->owns_page(page))glue_fatal(g);
  auto *region=static_cast<uint32_t *>(g->io->map_page(nullptr,page));
  if(!region||!g->io->writeback_page(0,page)){if(!g->io->release_page(0,page))glue_fatal(g);return false;}
  for(unsigned i=0;i<1024;i++)region[i]=0;
  region[0]=g->vmx_basic&0x7fffffff;
  if(!g->io->clear_vmcs(page))glue_fatal(g);
  ctx->cpu.page=ctx->composed_budget.vmcs=page;
 }
 if(g->shadow_large){
  if(!ctx->win_ept.root_hpa&&!nested_win_ept_init(g,ctx))goto done;
 }else if(!ctx->composed.root){
  if(!nested_ept_sparse_init(&ctx->composed,&g->io->sparse,&ctx->composed_budget,g->physical_bits))goto done;
 }
 ctx->composed_source=ctx->entry.eptp12;
 if(!g->io->switch_vmcs(*ctx->l1_page,ctx->cpu.page))goto done;
 loaded=true;ctx->entry.stage=3;
 if(fresh){
  for(unsigned i=0;i<sizeof host_fields/sizeof *host_fields;i++)
   if(!g->io->wr(host_fields[i],host_values[i]))goto done;
  uint64_t mg=0,mh=0;
  syle::hvcpu *hc=nested_hvcpu(g,ctx);
  if(!(hc&&hc->bound_pcpu()>=0&&hc->on_bound_pcpu())&&
     g->io->msr_list&&g->io->msr_list((unsigned)(ctx-g->cpus),&mg,&mh)){
   if(!g->io->wr(0x2006,mg)||!g->io->wr(0x2008,mh)||!g->io->wr(0x200a,mg))goto done;
  }
 }
#ifdef SYLE_L2_TSC_SCALING
 if(long_mode&&g->io->tsc_parameters)ctx->entry.tsc_sequence=nested_tsc_sequence(g,ctx,&tsc_offset,&multiplier);
 if(ctx->entry.tsc_sequence&&ctx->cpu.tsc_multiplier!=multiplier){
  if(!vmx_nested_batch_add(&batch,0x2032,multiplier))goto done;
  ctx->cpu.tsc_multiplier=multiplier;
 }
#endif
 for(unsigned i=0;i<g->plan->count;i++){
  uint32_t f=g->plan->fields[i].encoding;
  ctx->entry.field=f;
  uint64_t v=g->plan->fields[i].value;
  if(g->virtual_vpid&&f==0x401e)v&=~UINT64_C(32); /* flush L2 translations at VM transitions */
  /* Guest-state fields only. Physical controls always come from the L0 plan. */
  if(((f>>10)&3)==2 && f!=0x482e && f!=0x2804 && f!=0x2806){
   if(!nvmx_peek(&ctx->vmcs,f,&v))goto done;
   if(f==0x6804)v|=0x2000;
  }
  /* Page-table roots resolve through EPT02. Honor KVM's CR3, INVLPG,
   * interrupt-window and PAUSE controls; retain L0's other intercepts. */
  if((long_mode||unrestricted)&&f==0x4002){
   uint64_t primary;
   if(!nvmx_peek(&ctx->vmcs,f,&primary))goto done;
   const uint32_t selective_exits=(1u<<2)|(1u<<9)|(1u<<15)|(1u<<16)|(1u<<30);
   v=(v&~selective_exits)|(primary&selective_exits);
   if(g->yield_on_pause&&g->cpu_count>2&&ctx!=g->cpus&&long_mode&&
      (g->primary_caps&(UINT64_C(1)<<62)))v|=1u<<30;
  }
  if((long_mode||unrestricted)&&(f==0x6000||f==0x6002||f==0x6004||f==0x6006))
   if(!nvmx_peek(&ctx->vmcs,f,&v))goto done;
  if(g->io->pat_valid&&f==0x2804)v=inherited_pat;
  if(long_mode&&f==0x4012)v|=ia32e_entry;
  if(long_mode&&f==0x2806)v=ctx->l1_mode->efer|0x500;
  if(f==0x4016)v=(event&(1u<<31))?event:0;
  if(f==0x401a&&vmx_nested_event_has_len(event)&&
     (!nvmx_peek(&ctx->vmcs,f,&v)||!v||v>15))goto done;
  if(f==0x4018&&(event&(1u<<11))&&!nvmx_peek(&ctx->vmcs,f,&v))goto done;
  if(f==0x201a)v=g->shadow_large?ctx->win_ept.eptp:ctx->composed.eptp;
#ifdef SYLE_L2_TSC_SCALING
  if(ctx->entry.tsc_sequence){
   if(f==0x4002)v=(v&~L2_RDTSC_EXIT)|L2_TSC_OFFSET;
   if(f==0x401e)v|=L2_TSC_SCALE;
   if(f==0x2010)v=tsc_offset;
  }
#endif
  if(f==0x4004)v=UINT32_MAX;
  if(long_mode&&(f==0x4004||f==0x4006||f==0x4008))
   if(!nvmx_peek(&ctx->vmcs,f,&v))goto done;
  if(g->io->msr_list&&(f==0x400e||f==0x4010||f==0x4014)){
   uint64_t mg=0,mh=0;
   syle::hvcpu *hc=nested_hvcpu(g,ctx);
   if(!(hc&&hc->bound_pcpu()>=0&&hc->on_bound_pcpu())&&
      g->io->msr_list((unsigned)(ctx-g->cpus),&mg,&mh))v=LVS_MSR_COUNT;
  }
  /* Event delivery, the timer and hardware-saved MSRs may have changed
   * outside the reflected VMCS12 state. Always refresh those fields. */
  if(fresh||ctx->cpu.fields[i]!=v||f==0x482e||f==0x2804||f==0x2806||
     f==0x4016||f==0x4018||f==0x401a){
   if(!vmx_nested_batch_add(&batch,f,v))goto done;
   ctx->cpu.fields[i]=v;
  }
 }
 if(!g->io->batch(&batch,true))goto done;
 ctx->entry.stage=4;
 ctx->entry.long_mode=long_mode;
 ctx->entry.unrestricted=unrestricted;
#ifdef SYLE_NESTED_VMX_TIMER
 if(g->virtual_timer){
  uint64_t pin,exit;
  if(!nvmx_peek(&ctx->vmcs,0x4000,&pin)||!nvmx_peek(&ctx->vmcs,0x400c,&exit)||
     (exit&(1u<<22)))goto done; /* VM-exit timer save is not advertised. */
  if(pin&(1u<<6)){
   uint64_t count,tsc;
   if(!nvmx_peek(&ctx->vmcs,0x482e,&count)||!g->io->clock_sample(nullptr,&tsc)||
      tsc>UINT64_MAX-(count<<SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT))goto done;
   ctx->entry.timer_deadline=tsc+(count<<SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT);
   ctx->entry.timer_enabled=true;
  }
 }
#endif
#ifdef SYLE_TRACE_L2_CLOCK
 if((event&0x800007ffu)==0x800000ecu){
  ctx->entry.trace_timer_pending=true;
  if(g->io->timer_trace)g->io->timer_trace(ctx,VMX_GLUE_TIMER_SUBMIT);
 }
#endif
 if(g->switched_pmu&&(en&(1u<<13))){
  uint64_t guest;
  if(!nvmx_peek(&ctx->vmcs,0x2808,&guest)||!gpm_valid_global(guest))goto done;
  ctx->l1_native->pmu.global=(uint32_t)guest;
 }
 if(g->io->debug_entry)g->io->debug_entry(ctx);
 return nested_execute_slice(g);
done:
 if(loaded&&!g->io->switch_vmcs(ctx->cpu.page,*ctx->l1_page))glue_fatal(g);
 nested_drop_cpu(g);
 nested_drop_ept(g);
 return false;
}

struct cache_binding {const vmx_nested_glue *g; nested_l1_context *cpu;};
static bool cache_barrier(void *c){return static_cast<cache_binding *>(c)->g->io->ordering_barrier();}
static bool cache_maintain(void *c,bool *attempted){return static_cast<cache_binding *>(c)->g->io->cache_maintain(attempted);}
static bool cache_write(void *c,uint32_t f,uint64_t v){return static_cast<cache_binding *>(c)->g->io->wr(f,v);}
static bool cache_reentry(void *c){
 auto *binding=static_cast<cache_binding *>(c);
 return nested_reentry_event(binding->g,binding->cpu);
}
static bool nested_cache_complete(const vmx_nested_glue *g,nested_l1_context *ctx,uint64_t next,
                                  uint64_t flags,uint64_t blocking,bool ordering_only){
 cache_binding binding{g,ctx};
 const vmx_nested_cache_io io{&binding,cache_barrier,cache_maintain,cache_write,cache_reentry};
 return vmx_nested_cache_complete(&ctx->cache.failed,&ctx->cache.busy,next,flags,blocking,
                                  g->ordering_cache&&ordering_only,&io);
}
static bool nested_execute_slice(const vmx_nested_glue *g){
 struct nested_l1_context *ctx=(*g->current);
 bool long_mode=ctx->entry.long_mode,unrestricted=ctx->entry.unrestricted,reflect=false;
 ctx->entry.suspended=false;
 uint32_t previous_resume=ctx->l1_native->resume;
 unsigned attempt=0,limit=long_mode?32768u:32u;
 if(g->smp&&limit>256)limit=256;
 for(;attempt<limit;attempt++){
  ctx->entry.attempt=attempt;
  enum lvs_result outcome;
  bool was_prefetched=false;
#if defined(SYLE_HOST_PARALLEL) || defined(SYLE_HOST_SMP)
  if(ctx->entry.prefetched){
   outcome=ctx->entry.outcome;
   ctx->entry.prefetched=false;
   was_prefetched=true;
  }else
#endif
  {
   if(long_mode&&g->io->irq_active&&g->io->irq_active()){
    uint64_t pin,primary,rflags,block,entry_event;
    bool want_window=false;
    if(!nvmx_peek(&ctx->vmcs,0x4000,&pin)||!nvmx_peek(&ctx->vmcs,0x4002,&primary)||
       !g->io->rd(0x6820,&rflags)||!g->io->rd(0x4824,&block)||!g->io->rd(0x4016,&entry_event))break;
    int irq_state=g->io->l2_interrupt(ctx-g->cpus,(uint32_t)pin,block,
                                          rflags,&entry_event,&ctx->entry.halted,&want_window);
    if(irq_state<0)break;
    if(irq_state==2){attempt=limit;break;}
    if(irq_state==1&&!g->io->l2_stage(ctx-g->cpus,entry_event))break;
    if(!nested_sync_irq_window_direct(g,ctx,primary,want_window))break;
   }
#ifdef SYLE_L2_TSC_SCALING
   if(g->io->sequence_valid&&!nested_tsc_revalidate(g,ctx))break;
#endif
   if(g->smp){
    uint64_t ticks;
    if(!nested_preempt_ticks(g,ctx,&ticks)||!g->io->wr(0x482e,ticks))break;
   }
   ctx->l1_native->resume=ctx->cpu.launched;
   if(auto *hc=nested_hvcpu(g,ctx); hc&&hc->bound_pcpu()>=0){
    const uint64_t l1_gpa=(ctx->vmcs.current!=NVMX_NONE)?ctx->vmcs.current:ctx->vmcs.vmcs_region;
    if(!hc->nested_l2_active()&&hc->enter_nested_l2(l1_gpa,ctx->cpu.page,false,0)!=syle::hv_status::ok){
     ctx->l1_native->resume=previous_resume;
     break;
    }
    if(!hc->on_bound_pcpu()){
     outcome=g->io->enter(ctx,attempt==0);
    }else{
     syle::hv_exit l2_exit{};
     const auto rst=hc->run(l2_exit);
     if(rst==syle::hv_status::unsupported){
      outcome=g->io->enter(ctx,attempt==0);
     }else if(rst==syle::hv_status::host_dirty){
      if(ctx->l1_state)ctx->l1_state->host_dirty=true;
      outcome=LVS_HOST_DIRTY;
     }else{
      outcome=(rst==syle::hv_status::ok)?LVS_EXIT:LVS_ENTRY_FAILED;
      if(rst==syle::hv_status::ok&&ctx->l1_native)ctx->l1_native->entry_status=1;
     }
    }
   }else{
    outcome=g->io->enter(ctx,attempt==0);
   }
   ctx->l1_native->resume=previous_resume;
  }
  if(outcome==LVS_HOST_DIRTY||!g->io->host_safe())glue_fatal(g);
  if(outcome!=LVS_EXIT||ctx->l1_native->entry_status!=1){
   g->io->rd(0x4400,&ctx->entry.vm_instruction_error);break;
  }
  ctx->cpu.launched=true;
  if(!g->io->rd(0x4402,&ctx->entry.reason)||!g->io->rd(0x6400,&ctx->entry.qualification))break;
  if(g->io->debug_exit)g->io->debug_exit(ctx);
  ctx->entry.entered=!(ctx->entry.reason>>31);
  if(!ctx->entry.entered)break;
#ifdef SYLE_TRACE_L2_CLOCK
  if(ctx->entry.trace_timer_pending){
   uint64_t vectoring;
   if(!g->io->rd(0x4408,&vectoring))break;
   if((vectoring&0x800007ffu)!=0x800000ecu){
    if(g->io->timer_trace)g->io->timer_trace(ctx,VMX_GLUE_TIMER_DELIVER);
    ctx->entry.trace_timer_pending=false;
   }
  }
#endif
  int cache_intercept=nested_cache_intercept(ctx);
  if(cache_intercept<0)break;
  if(cache_intercept){reflect=nested_save_exit(g);break;}
  if(ctx->entry.reason==29){
   uint64_t primary,regs[16],ip,fl,sz,cs;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<23)){reflect=nested_save_exit(g);break;}
   if(!g->io->rd(0x0802,&cs)||(cs&3)||!g->io->rd(0x681e,&ip)||!g->io->rd(0x6820,&fl)||!g->io->rd(0x440c,&sz))break;
   for(unsigned i=0;i<16;i++)if(!g->io->read_reg(ctx->l1_native->gpr,i,&regs[i]))goto done;
   if(!g->io->debug_apply(ctx,regs,ip,fl,ctx->entry.qualification,sz))break;
   unsigned reg=(ctx->entry.qualification>>8)&15;
   if((ctx->entry.qualification&16)&&reg!=4&&!g->io->write_reg(ctx->l1_native->gpr,reg,regs[reg]))break;
   if(!g->io->wr(0x4016,0))break;
   continue;
  }
  if(g->io->pmu_rdpmc&&ctx->entry.reason==15){
   uint64_t primary,cs,ip,len,count,flags;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<11)){reflect=nested_save_exit(g);break;}
   if(!g->io->rd(0x0802,&cs)||!g->io->rd(0x681e,&ip)||!g->io->rd(0x440c,&len)||len!=2||!g->io->rd(0x6820,&flags))break;
   if(!g->io->pmu_rdpmc(ctx,cs&3,&count)){
    if(!g->io->wr(0x4018,0)||!g->io->wr(0x4016,0x80000b0d))break;
   }else{
    ctx->l1_native->gpr[0]=(uint32_t)count;
    ctx->l1_native->gpr[3]=count>>32;
    if(!g->io->wr(0x681e,ip+len)||!g->io->wr(0x6820,flags&~UINT64_C(0x10000))||!g->io->wr(0x4016,0))break;
   }
   continue;
  }
  if(ctx->entry.reason==16){
   uint64_t primary;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<12)){reflect=nested_save_exit(g);break;}
   if(!nested_rdtsc(g)||!g->io->wr(0x4016,0))break;
   continue;
  }
  if(g->ordering_cache&&ctx->entry.reason==54&&long_mode){
   uint64_t cs,ip,len,flags,blocking;
   if(ctx->entry.qualification||!g->io->rd(0x0802,&cs)||(cs&3)||!g->io->rd(0x681e,&ip)||
      !g->io->rd(0x440c,&len)||len!=2||ip>UINT64_MAX-len||!g->io->rd(0x6820,&flags)||
      (flags&(1u<<8))||!g->io->rd(0x4824,&blocking)||(blocking&~UINT64_C(0xb))||
      (blocking&3)==3||((blocking&1)&&!(flags&0x200)))break;
   /* Legacy ordering-only policy; device coherency is not established here. */
   if(!nested_cache_complete(g,ctx,ip+len,flags,blocking,true))break;
   continue;
  }
  if(ctx->entry.reason==54&&unrestricted&&!long_mode){
   uint64_t ip,len;
   if(ctx->entry.qualification||!g->io->rd(0x681e,&ip)||!g->io->rd(0x440c,&len)||len!=2||ip>UINT64_MAX-len||
      !nested_cache_complete(g,ctx,ip+len,0,0,false))break;
   continue;
  }
#if NESTED_L1_CPUS > 2
  if(ctx->entry.reason==40){
   uint64_t primary,len,rip,flags;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<30)){reflect=nested_save_exit(g);break;}
   if(!g->io->rd(0x440c,&len)||!len||len>15||!g->io->rd(0x681e,&rip)||rip>UINT64_MAX-len||
      !g->io->rd(0x6820,&flags)||!g->io->wr(0x681e,rip+len)||!g->io->wr(0x6820,flags&~UINT64_C(0x10000))||
      !nested_reentry_event(g,ctx))break;
   /* Yield immediately. Give peers a bounded head start when the AP
    * cannot receive L2 interrupts, as at Linux's early CPU barriers. */
   if(!(flags&0x200))ctx->pause_backoff=8;
   attempt=limit;
   break;
  }
#endif
  if(ctx->entry.reason==52){
   if(!g->smp)break;
#ifdef SYLE_NESTED_VMX_TIMER
   if(g->virtual_timer&&ctx->entry.timer_enabled){
    uint64_t tsc;
    if(!g->io->clock_sample(nullptr,&tsc))break;
    if(tsc>=ctx->entry.timer_deadline){
     reflect=nested_save_exit(g);
#ifdef SYLE_TRACE_L2_CLOCK
     if(reflect)if(g->io->timer_trace)g->io->timer_trace(ctx,VMX_GLUE_TIMER_EXPIRED);
#endif
     break;
    }
   }
#endif
   if(!nested_reentry_event(g,ctx))break;
   if(was_prefetched&&g->io->has_event&&g->io->has_event(ctx-g->cpus))continue;
   attempt=limit;
   break;
  }
  if(ctx->entry.reason==7){
   uint64_t primary;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<2)){reflect=nested_save_exit(g);break;}
   if(!nested_reentry_event(g,ctx))break;
   continue;
  }
  if(ctx->entry.reason==12){
   uint64_t primary,len,rip,flags,block;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if(primary&(1u<<7)){reflect=nested_save_exit(g);break;}
   if(!g->io->rd(0x440c,&len)||len!=1||!g->io->rd(0x681e,&rip)||rip>UINT64_MAX-1||
      !g->io->rd(0x6820,&flags)||(flags&(1u<<8))||!g->io->rd(0x4824,&block)||(block&~UINT64_C(0xb))||
      ((flags&0x10000)&&!g->io->wr(0x6820,flags&~UINT64_C(0x10000)))||
      ((block&3)&&!g->io->wr(0x4824,block&~UINT64_C(3)))||
      !g->io->wr(0x681e,rip+1)||!nested_reentry_event(g,ctx))break;
   ctx->entry.halted=true;
   ctx->entry.halt_if=(flags&0x200)!=0;
   attempt=limit;
   break;
  }
  if(ctx->entry.reason==28&&long_mode&&(ctx->entry.qualification&15)==8&&
     g->io->irq_active&&g->io->irq_active()){
   uint64_t primary,cs,ip,len,flags,block,value=0;
   unsigned access=(ctx->entry.qualification>>4)&3,reg=(ctx->entry.qualification>>8)&15;
   if(!nvmx_peek(&ctx->vmcs,0x4002,&primary))break;
   if((primary&(1u<<(access?20:19)))||
      (g->io->rd(0x6820,&flags)&&(flags&(1u<<8)))){reflect=nested_save_exit(g);break;}
   if((ctx->entry.qualification&~UINT64_C(0xf3f))||access>1||!g->io->rd(0x0802,&cs)||(cs&3)||
      !g->io->rd(0x681e,&ip)||!g->io->rd(0x440c,&len)||!len||len>15||ip>UINT64_MAX-len||
      !g->io->rd(0x6820,&flags)||!g->io->rd(0x4824,&block)||(block&~UINT64_C(0xb)))break;
   if(access==0){
    if(!g->io->read_reg(ctx->l1_native->gpr,reg,&value))break;
    if(value>15){if(!g->io->wr(0x4018,0)||!g->io->wr(0x4016,0x80000b0d))break;continue;}
    if(!g->io->cr8(ctx-g->cpus,true,&value))break;
   }else{
    if(!g->io->cr8(ctx-g->cpus,false,&value)||
       !g->io->write_reg(ctx->l1_native->gpr,reg,value))break;
   }
   if(((flags&0x10000)&&!g->io->wr(0x6820,flags&~UINT64_C(0x10000)))||
      ((block&3)&&!g->io->wr(0x4824,block&~UINT64_C(3)))||
      !g->io->wr(0x681e,ip+len)||!nested_reentry_event(g,ctx))break;
   continue;
  }
  if(ctx->entry.reason!=48){
   if(ctx->entry.reason==18||ctx->entry.reason==30||ctx->entry.reason==10||
      ctx->entry.reason==55||ctx->entry.reason==14||ctx->entry.reason==28||ctx->entry.reason==31||ctx->entry.reason==32)reflect=nested_save_exit(g);
   if(ctx->entry.reason==0){
    uint64_t info,bitmap;
    if(g->io->rd(0x4404,&info)&&(info&0x800007ffu)==0x8000030du&&
       nvmx_peek(&ctx->vmcs,0x4004,&bitmap)&&(bitmap&(1u<<13)))reflect=nested_save_exit(g);
   }
   break;
  }
  if(!g->io->rd(0x2400,&ctx->entry.gpa))break;
  const struct nested_ept_policy policy={ctx->vmcs.physical_bits,g->shadow_large,g->shadow_large};
  uint64_t base=ctx->entry.gpa&~UINT64_C(4095);
  struct nested_ept_result resolved=nested_ept_walk_memory_classified(ctx->entry.eptp12,base,
    1,g->io->ram_page,nullptr,&policy);
  /* EPT12 reached a device leaf. Never give EPT02 a host device page. */
  if(g->io->device_access&&resolved.status==NESTED_EPT_L0_BACKING_DENIED&&resolved.leaf_resolved&&
     (resolved.l1_gpa==UINT64_C(0xfee00000)||resolved.l1_gpa==UINT64_C(0xfed00000)||
      resolved.l1_gpa==UINT64_C(0xfec00000))){
   unsigned access=ctx->entry.qualification&7;
   if((access&resolved.effective12)!=access)resolved.status=NESTED_EPT_L1_DENIED;
   else if((access==1||access==2)&&g->io->device_access(ctx,resolved.l1_gpa))continue;
  }
  resolved=nested_sparse_walk_access(resolved,ctx->entry.qualification&7);
  ctx->entry.walk_status=resolved.status;
  if(resolved.status==NESTED_EPT_MISCONFIG){
   /* KVM encodes MMIO in deliberately misconfigured EPT12 entries. */
   ctx->entry.reason=49;ctx->entry.qualification=0;
   reflect=nested_save_exit(g);break;
  }
  if(resolved.status==NESTED_EPT_L1_DENIED){
   ctx->entry.qualification=(ctx->entry.qualification&0x187)|((uint64_t)resolved.effective12<<3);
   reflect=nested_save_exit(g);break;
  }
  if(resolved.status!=NESTED_EPT_OK)break;
  if(g->shadow_large){
   if(!nested_win_ept_fill_2m(g,ctx,base,&resolved)){
   syle::diag::direct();
   log_text("NESTED.fill l1_gpa=");log_hex(resolved.l1_gpa);log_text(" leaf_type=");log_hex(resolved.leaf_type);
   log_text(" ignore_pat=");log_hex(resolved.ignore_pat);log_text(" walk_type=");log_hex(resolved.walk_type);
   log_text(" perms12=");log_hex(resolved.effective12);log_text(" perms02=");log_hex(resolved.effective02);
   log_text("\n");break;
   }
  }else{
  /* Keep the composed EPT bounded as the guest touches fresh pages. */
  if(ctx->composed_budget.pages>502&&!nested_ept_sparse_reset(&ctx->composed))break;
  ctx->entry.fill_status=nested_ept_sparse_fill(&ctx->composed,base,&resolved);
  if(ctx->entry.fill_status==NESTED_SPARSE_EXISTS){
   /* L1 can relax a cached read-only SPTE without an explicit flush. */
   if(!nested_ept_sparse_reset(&ctx->composed))break;
   ctx->entry.fill_status=nested_ept_sparse_fill(&ctx->composed,base,&resolved);
  }
  if(ctx->entry.fill_status!=NESTED_SPARSE_OK){
   syle::diag::direct();
   log_text("NESTED.fill l1_gpa=");log_hex(resolved.l1_gpa);log_text(" leaf_type=");log_hex(resolved.leaf_type);
   log_text(" ignore_pat=");log_hex(resolved.ignore_pat);log_text(" walk_type=");log_hex(resolved.walk_type);
   log_text(" perms12=");log_hex(resolved.effective12);log_text(" perms02=");log_hex(resolved.effective02);
   log_text("\n");break;
  }
  }
  if(!nested_reentry_event(g,ctx))break;
 }
 if(g->smp&&attempt==limit){
   uint64_t pin,exit;
   uint8_t vector;
   if(nvmx_peek(&ctx->vmcs,0x4000,&pin)&&(pin&1)&&
      nvmx_peek(&ctx->vmcs,0x400c,&exit)&&(exit&(1u<<15))&&
      g->io->l1_irq_poll&&g->io->l1_irq_poll(&vector)){
    /* ACK-on-exit consumes the selected L1 LAPIC interrupt. Report its
     * real vector to KVM after committing the saved L2 state. */
    ctx->entry.reason=1;
    ctx->entry.interrupt_vector=vector;
    reflect=nested_save_exit(g)&&g->io->l1_irq_accept(vector);
    goto done;
   }
   /* L0's timer expires while L2 owns the register bank. Keep VMCS02
    * parked and switch the other L1 CPU in. The virtual KVM entry only
    * completes when a real L2 exit is reflected to the owning L1 CPU. */
   ctx->entry.suspended=true;
   if(!g->io->switch_vmcs(ctx->cpu.page,*ctx->l1_page))glue_fatal(g);
   return true;
 }
done:
 if(reflect&&ctx->irq0_cost.pending&&ctx->entry.reason==30){
  uint64_t q=ctx->entry.qualification;
  if((q&0xffff003f)==0x00200000&&(uint8_t)ctx->l1_native->gpr[0]==0x60)ctx->irq0_cost.eoi=true;
  if(ctx->irq0_cost.eoi&&(q&0xffff003f)==0x00210000&&!(ctx->l1_native->gpr[0]&1)){
   uint64_t ticks=(*g->reference)-ctx->irq0_cost.begin;
   ctx->irq0_cost.pending=false;ctx->irq0_cost.elapsed+=ticks;ctx->irq0_cost.samples++;
   ctx->irq0_cost.ops_total+=ctx->irq0_cost.vmx_ops-ctx->irq0_cost.ops_begin;
   if(ticks>=40000)ctx->irq0_cost.over_period++;
   if(ctx->irq0_cost.samples==256||ctx->irq0_cost.samples==1024)g->io->irq0_report();
  }
 }
 if(!reflect)g->io->rd(0x681e,&ctx->entry.exit_rip);
 if(!g->io->switch_vmcs(ctx->cpu.page,*ctx->l1_page))glue_fatal(g);
 if(auto *hc=nested_hvcpu(g,ctx))(void)hc->drain_nested_l2();
 if(reflect)reflect=nested_reflect_host(g);
 if(!reflect){nested_drop_cpu(g);nested_drop_ept(g);}
 return reflect;
}
static bool nested_resume_slice(const vmx_nested_glue *g){
 struct nested_l1_context *ctx=(*g->current);
 if(ctx->cache.failed||ctx->cache.busy){ctx->cache.failed=true;return false;}
 if(!ctx->entry.suspended||!g->io->switch_vmcs(*ctx->l1_page,ctx->cpu.page))return false;
 return nested_execute_slice(g);
}

static void nested_drop_all(const vmx_nested_glue *g,bool keep_suspended){
 if(!g->enabled)return;
 for(unsigned i=0;i<g->cpu_count;i++){
  (*g->current)=&g->cpus[i];
  if(keep_suspended&&(*g->current)->entry.suspended)continue;
  nested_drop_cpu(g);nested_drop_ept(g);
 }
 (*g->current)=g->cpus;
}

}  // namespace

void vmx_nested_glue_drop_cpu(const vmx_nested_glue *g){nested_drop_cpu(g);}
void vmx_nested_glue_drop_ept(const vmx_nested_glue *g){nested_drop_ept(g);}
void vmx_nested_glue_drop_all(const vmx_nested_glue *g,bool keep){nested_drop_all(g,keep);}
bool vmx_nested_glue_reset_shadow(const vmx_nested_glue *g,nested_l1_context *ctx){
 vmx_nested_win_ept_state st{ctx->win_ept.root_hpa,ctx->win_ept.eptp,ctx->win_ept.pages};
 shadow_ctx s{g,ctx};
 const auto io=make_shadow_io(&s);
 const bool ok=vmx_nested_win_ept_reset(&st,&io);
 publish_shadow(ctx,st);
 return ok;
}
bool vmx_nested_glue_reflect_host(const vmx_nested_glue *g){return nested_reflect_host(g);}
bool vmx_nested_glue_reentry_event(const vmx_nested_glue *g,nested_l1_context *ctx){return nested_reentry_event(g,ctx);}
bool vmx_nested_glue_preempt_ticks(const vmx_nested_glue *g,const nested_l1_context *ctx,uint64_t *ticks){
 return nested_preempt_ticks(g,ctx,ticks);
}
bool vmx_nested_glue_run_entry(const vmx_nested_glue *g){return nested_run_entry(g);}
bool vmx_nested_glue_resume_cpu(const vmx_nested_glue *g,unsigned id,bool *resumed){
 *resumed=false;
 if(!g->enabled)return true;
 if(id>=g->cpu_count||!g->cpus||!g->current)return false;
 if(!g->cpus[id].entry.suspended)return true;
 auto *previous=*g->current;
 *resumed=true;*g->current=&g->cpus[id];
 const bool ok=nested_resume_slice(g);
 *g->current=previous;
 return ok;
}
syle_nested_status vmx_nested_glue_handle_insn(const vmx_nested_insn_io *io,uint32_t reason,uint64_t rip,
                                             uint32_t len,uint64_t q,uint64_t flags){
 return vmx_nested_execute_root_insn(io,reason,rip,len,q,flags)?SYLE_NESTED_CONTINUE:SYLE_NESTED_FAULT;
}
syle_nested_status vmx_nested_glue_handle_msr(const vmx_nested_insn_io *io,uint32_t msr,bool write,uint64_t *value){
 if(write||!value)return SYLE_NESTED_FAULT;
 return vmx_nested_read_msr_value(io,msr,value)?SYLE_NESTED_CONTINUE:SYLE_NESTED_FAULT;
}
syle_nested_status vmx_nested_glue_enter_l2_slice(const vmx_nested_glue *g,uint64_t *consumed){
 if(!nested_resume_slice(g))return SYLE_NESTED_FAULT;
 if(consumed)*consumed=1;
 return SYLE_NESTED_CONTINUE;
}

vmx_nested_caps_config vmx_nested_glue_caps(bool extended,bool pmu,uint64_t extra_cr4,
                                          bool smp,uint64_t secondary,bool timer,unsigned timer_shift){
 vmx_nested_caps_config caps{};
 caps.windows_profile=extended;
 caps.pmu_available=extended&&pmu;
 caps.extra_cr4=extended?extra_cr4:0;
 caps.secondary_tsc_scaling=smp&&(secondary&(UINT64_C(1)<<39));
 caps.vmx_timer_enabled=timer;
 caps.timer_shift=timer?timer_shift:0;
 return caps;
}

bool vmx_nested_glue_bind(vmx_nested_engine *engine,const vmx_nested_host_hooks *hooks,
                         bool smp,syle_nested_ops *ops){
 if(!hooks)return false;
 auto bound=*hooks;
 if(!smp)bound.enter_l2_slice=nullptr;
 return vmx_nested_engine_bind(engine,&bound,ops);
}

bool vmx_nested_glue_ram_page(const vmx_nested_ept01_page *p,uint64_t *hpa,const uint64_t **view,uint8_t *perms){
 if(!p||!hpa||!view||!perms||!p->map_page||!p->owns_page)return false;
 for(auto index:p->indices)if(index>=512)return false;
 for(unsigned i=0;i<3;i++){
  const auto *parent=static_cast<const uint64_t *>(p->map_page(p->ctx,p->tables[i]));
  if(!parent||parent[p->indices[i]]!=(p->tables[i+1]|7))return false;
 }
 const auto *pt=static_cast<const uint64_t *>(p->map_page(p->ctx,p->tables[3]));
 // EPT02 currently maps WB RAM only. Reject other EPT01 cache types.
 if(!pt||pt[p->indices[3]]!=(p->ram|0x37)||!p->owns_page(p->ctx,p->ram))return false;
 const auto *ram=static_cast<const uint64_t *>(p->map_page(p->ctx,p->ram));
 if(!ram)return false;
 *perms=7;*hpa=p->ram;*view=ram;return true;
}

bool vmx_nested_glue_ram_address(const nested_l1_context *ctx,uint64_t gpa,unsigned access,
                                bool (*ram_page)(void *,uint64_t,uint8_t,uint64_t *,const uint64_t **,uint8_t *),
                                void *ram_ctx,uint64_t *l1){
 if(!ctx||!ram_page||!l1)return false;
 const nested_ept_policy policy{ctx->vmcs.physical_bits,true,true};
 const auto r=nested_ept_walk_memory_classified(ctx->entry.eptp12,gpa,access,ram_page,ram_ctx,&policy);
 if(r.status!=NESTED_EPT_OK||!r.leaf_resolved)return false;
 *l1=r.l1_gpa;return true;
}

bool vmx_nested_glue_device_state(const vmx_nested_glue *g,nested_l1_context *ctx,vmx_nested_device_state *out){
 if(!g||!g->io||!ctx||!ctx->l1_native||!out||!g->io->rd||!g->io->read_reg)return false;
 vmx_nested_device_state next{};
 auto *s=&next;
 const auto rd=g->io->rd;
 uint64_t ss,ds,es,vector;
 if(!rd(0x0802,&s->cs)||(s->cs&3)||!rd(0x4816,&s->ar)||!(s->ar&(1u<<13))||
    !rd(0x6808,&s->cs_base)||!rd(0x680a,&ss)||!rd(0x680c,&ds)||!rd(0x6806,&es)||ss||ds||es||
    !rd(0x6800,&s->cr0)||!rd(0x6802,&s->cr3)||!rd(0x6804,&s->cr4)||!rd(0x2806,&s->efer)||
    !rd(0x4408,&vector)||(vector&(1u<<31))||!rd(0x640a,&s->gla)||!rd(0x681e,&s->rip)||
    !rd(0x6820,&s->flags)||(s->flags&(1u<<8))||!rd(0x4824,&s->block)||(s->block&~UINT64_C(0xb)))return false;
 for(unsigned i=0;i<16;i++)if(!g->io->read_reg(ctx->l1_native->gpr,i,&s->regs[i]))return false;
 *out=next;
 return true;
}

bool vmx_nested_glue_device_retire(const vmx_nested_glue *g,nested_l1_context *ctx,const vmx_nested_device_state *s,
                                  bool store,unsigned reg,uint64_t value,uint64_t next_rip){
 if(!g||!g->io||!ctx||!ctx->l1_native||!s||!g->io->wr)return false;
 if(!store&&(reg>=16||!g->io->write_reg||!g->io->write_reg(ctx->l1_native->gpr,reg,value)))return false;
 const auto wr=g->io->wr;
 return (!(s->flags&0x10000)||wr(0x6820,s->flags&~UINT64_C(0x10000)))&&
        (!(s->block&3)||wr(0x4824,s->block&~UINT64_C(3)))&&
        wr(0x681e,next_rip)&&vmx_nested_glue_reentry_event(g,ctx);
}

bool vmx_nested_glue_register_burst(nested_l1_context *ctx, const vmx_nested_register_burst_ops *ops) {
    if (!ctx || !ops || !ops->gpr || !ops->entry_status || !ops->resume || !ops->events_idle ||
        !ops->read_field || !ops->write_field || !ops->read_reg || !ops->write_reg ||
        !ops->can_enter || !ops->enter)
        return false;
    for (unsigned burst = 0; burst < 32u && *ops->entry_status == 1u; ++burst) {
        if (!ops->events_idle(ops->ctx))
            return false;
        uint64_t reason = 0, info = 0, flags = 0, rip = 0, len = 0, cs = 0, ar = 0, base = 0, block = 0, vector = 0, event = 0;
        if (!ops->read_field(ops->ctx, 0x4402u, &reason))
            return false;
        if (reason != 23u && reason != 25u)
            break;
        if (!ops->read_field(ops->ctx, 0x440eu, &info) || !ops->read_field(ops->ctx, 0x6820u, &flags))
            return false;
        const unsigned data = static_cast<unsigned>((info >> 3u) & 15u);
        const unsigned field = static_cast<unsigned>((info >> 28u) & 15u);
        if (!(info & (1u << 10u)) || (flags & (512u | 256u)) || field == 4u || data == 4u)
            break;
        if (!ops->read_field(ops->ctx, 0x0802u, &cs) || !ops->read_field(ops->ctx, 0x4816u, &ar) ||
            !ops->read_field(ops->ctx, 0x6808u, &base) || !ops->read_field(ops->ctx, 0x4824u, &block) ||
            !ops->read_field(ops->ctx, 0x4408u, &vector) || !ops->read_field(ops->ctx, 0x4016u, &event) ||
            !ops->read_field(ops->ctx, 0x440cu, &len) || !ops->read_field(ops->ctx, 0x681eu, &rip))
            return false;
        if ((cs & 3u) || (ar & ~UINT64_C(1)) != 0xa09au || base || block || (vector >> 31u) || event ||
            (len != 3u && len != 4u) || rip > UINT64_MAX - len ||
            (((rip + len) >> 47u) != 0u && ((rip + len) >> 47u) != 0x1ffffu))
            break;
        nvmx_request request{};
        request.op = (reason == 23u) ? NVMX_READ : NVMX_WRITE;
        request.flags = flags;
        if (!ops->read_reg(ops->gpr, field, &request.field) ||
            !ops->read_reg(ops->gpr, data, &request.value))
            return false;
        const nvmx_result result = nvmx_execute(&ctx->vmcs, request);
        if (result.status != NVMX_SUCCESS && result.status != NVMX_FAIL_VALID && result.status != NVMX_FAIL_INVALID)
            return false;
        if (result.status == NVMX_SUCCESS && reason == 23u && !ops->write_reg(ops->gpr, data, result.value))
            return false;
        if (!ops->write_field(ops->ctx, 0x6820u, result.flags) ||
            !ops->write_field(ops->ctx, 0x681eu, rip + len))
            return false;
        ctx->last_field = request.field;
        ctx->irq0_cost.vmx_ops++;
        if (ops->vcpu_entries)
            (*ops->vcpu_entries)++;
        if (ops->ap_entries)
            (*ops->ap_entries)++;
        *ops->resume = 1u;
        if (!ops->can_enter(ops->ctx) || !ops->enter(ops->ctx))
            return false;
    }
    return true;
}

extern "C" bool vmx_nested_glue_device_access(const vmx_nested_glue *g,
                                              nested_l1_context *ctx,
                                              uint64_t base,
                                              const vmx_nested_device_access_ops *ops) {
    if (!g || !ctx || !ops || !ops->decode_validate)
        return false;
    vmx_nested_device_state state{};
    if (!vmx_nested_glue_device_state(g, ctx, &state))
        return false;
    uint8_t bytes[15]{};
    size_t size = 0;
    bool decoded = false;
    uint64_t linear = 0, next_rip = 0, store_value = 0;
    unsigned width = 0, reg = 0;
    bool write = false;
    if (!ops->decode_validate(ops->ctx, &state, ctx->entry.qualification, ctx->entry.gpa,
                              bytes, &size, &decoded, &linear, &next_rip,
                              &width, &write, &reg, &store_value)) {
        uint64_t opcode = 0;
        const size_t lim = size < 4u ? size : 4u;
        for (size_t i = 0; i < lim; ++i)
            opcode |= static_cast<uint64_t>(bytes[i]) << (8u * i);
        if (ops->log_decode_fail)
            ops->log_decode_fail(ops->ctx, size, opcode, state.gla, decoded, linear, width);
        return false;
    }
    const unsigned off = static_cast<unsigned>(ctx->entry.gpa & 4095u);
    uint64_t value64 = store_value;
    if (base == UINT64_C(0xfee00000)) {
        uint32_t value32 = static_cast<uint32_t>(value64);
        if (width != 4u || !ops->access_lapic || !ops->access_lapic(ops->ctx, off, write, &value32))
            return false;
        value64 = value32;
    } else if (base == UINT64_C(0xfec00000)) {
        uint32_t value32 = static_cast<uint32_t>(value64);
        if (width != 4u || !ops->access_ioapic || !ops->access_ioapic(ops->ctx, off, write, &value32))
            return false;
        value64 = value32;
    } else if (base == UINT64_C(0xfed00000)) {
        return ops->access_hpet && ops->access_hpet(ops->ctx, &state, off, width, write, value64);
    } else {
        return false;
    }
    return vmx_nested_glue_device_retire(g, ctx, &state, write, reg, value64, next_rip);
}

namespace {

bool nested_fwd_vmcs_read(void *raw, uint32_t field, uint64_t *val) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->vmcs_read && cfg->vmcs_read(cfg->insn_ctx, field, val);
}

bool nested_fwd_vmcs_write(void *raw, uint32_t field, uint64_t val) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->vmcs_write && cfg->vmcs_write(cfg->insn_ctx, field, val);
}

bool nested_fwd_gpr_read(void *raw, unsigned reg, uint64_t *val) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->gpr_read && cfg->gpr_read(cfg->insn_ctx, reg, val);
}

bool nested_fwd_gpr_write(void *raw, unsigned reg, uint64_t val) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->gpr_write && cfg->gpr_write(cfg->insn_ctx, reg, val);
}

bool nested_fwd_cs_identity(void *raw, uint64_t cs, uint64_t ar) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->cs_identity && cfg->cs_identity(cfg->insn_ctx, cs, ar);
}

size_t nested_fwd_fetch_insn(void *raw, uint64_t rip, uint8_t out[15]) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return (cfg && cfg->fetch_insn) ? cfg->fetch_insn(cfg->insn_ctx, rip, out) : 0u;
}

bool nested_fwd_translate_gva(void *raw, uint64_t ea, bool write, uint64_t *gpa) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->translate_gva && cfg->translate_gva(cfg->insn_ctx, ea, write, gpa);
}

bool nested_fwd_ram_range(void *raw, uint64_t gpa, size_t len) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->ram_range && cfg->ram_range(cfg->insn_ctx, gpa, len);
}

bool nested_fwd_read_ram(void *raw, uint64_t gpa, void *out, size_t len) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->read_ram && cfg->read_ram(cfg->insn_ctx, gpa, out, len);
}

bool nested_fwd_write_ram(void *raw, uint64_t gpa, const void *src, size_t len) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    return cfg && cfg->write_ram && cfg->write_ram(cfg->insn_ctx, gpa, src, len);
}

bool nested_check_other_cpu_owns(void *raw, uint64_t page) noexcept {
    const auto *cfg = static_cast<const syle_nested_config *>(raw);
    if (!cfg || !cfg->cpus || !cfg->current || !*cfg->current)
        return false;
    return syle_nested_other_cpu_owns_region(cfg->cpus, cfg->cpu_count, *cfg->current, page);
}

syle_nested_status nested_bound_handle_insn(void *raw, uint32_t cpu_id, uint32_t reason, uint64_t rip,
                                            uint32_t insn_len, uint64_t qualification, uint64_t rflags) noexcept {
    (void)cpu_id;
    const auto *b = static_cast<const syle_nested_binding *>(raw);
    if (!b || !b->snapshot)
        return SYLE_NESTED_FAULT;
    const syle_nested_config cfg = b->snapshot(b->cb_ctx);
    return syle_nested_handle_insn(&cfg, reason, rip, insn_len, qualification, rflags);
}

syle_nested_status nested_bound_handle_msr(void *raw, uint32_t cpu_id, uint32_t msr, bool write,
                                           uint64_t *value) noexcept {
    (void)cpu_id;
    const auto *b = static_cast<const syle_nested_binding *>(raw);
    if (!b || !b->snapshot)
        return SYLE_NESTED_FAULT;
    const syle_nested_config cfg = b->snapshot(b->cb_ctx);
    return syle_nested_handle_msr(&cfg, msr, write, value);
}

syle_nested_status nested_bound_enter_l2_slice(void *raw, uint32_t cpu_id, uint64_t budget,
                                               uint64_t *consumed) noexcept {
    (void)cpu_id;
    (void)budget;
    const auto *b = static_cast<const syle_nested_binding *>(raw);
    if (!b || !b->snapshot)
        return SYLE_NESTED_FAULT;
    const syle_nested_config cfg = b->snapshot(b->cb_ctx);
    return syle_nested_enter_l2_slice(&cfg, consumed);
}

bool nested_bound_quiesce(void *raw) noexcept {
    const auto *b = static_cast<const syle_nested_binding *>(raw);
    if (!b || !b->snapshot)
        return false;
    const syle_nested_config cfg = b->snapshot(b->cb_ctx);
    syle_nested_drop_all(&cfg, true);
    return true;
}

bool nested_bound_release(void *raw) noexcept {
    const auto *b = static_cast<const syle_nested_binding *>(raw);
    if (!b || !b->snapshot)
        return false;
    const syle_nested_config cfg = b->snapshot(b->cb_ctx);
    syle_nested_drop_all(&cfg, false);
    return true;
}

}  // namespace

extern "C" {

struct vmx_nested_caps_config syle_vm_nested_build_caps(const struct syle_nested_config *cfg) {
    if (!cfg)
        return vmx_nested_caps_config{};
    return vmx_nested_glue_caps(cfg->extended_caps, cfg->pmu_available, cfg->extra_cr4, cfg->smp,
                                cfg->secondary_caps, cfg->virtual_timer, cfg->cap_timer_shift);
}

struct vmx_nested_glue syle_vm_nested_build_glue(const struct syle_nested_config *cfg) {
    vmx_nested_glue g{};
    if (!cfg)
        return g;
    g.io = cfg->glue_io;
    g.cpus = cfg->cpus;
    g.current = cfg->current;
    g.plan = cfg->plan;
    g.reference = cfg->reference;
    g.tsc_origin = cfg->tsc_origin;
    g.vmxon_page = cfg->vmxon_page;
    g.host_vmcs = cfg->host_vmcs;
    g.vmx_basic = cfg->vmx_basic;
    g.primary_caps = cfg->primary_caps;
    g.secondary_caps = cfg->secondary_caps;
    g.extra_cr4_mask = cfg->extra_cr4_mask;
    g.cpu_count = cfg->cpu_count;
    g.physical_bits = cfg->physical_bits;
    g.timer_shift = cfg->timer_shift;
    g.enabled = cfg->enabled;
    g.smp = cfg->smp;
    g.shadow_large = cfg->shadow_large;
    g.virtual_vpid = cfg->virtual_vpid;
    g.switched_pmu = cfg->switched_pmu;
    g.ordering_cache = cfg->ordering_cache;
    g.virtual_timer = cfg->virtual_timer;
    g.yield_on_pause = cfg->yield_on_pause;
    g.hv_cpus = cfg->hv_cpus;
    return g;
}

bool syle_nested_other_cpu_owns_region(const struct nested_l1_context *cpus, unsigned cpu_count,
                                       const struct nested_l1_context *current, uint64_t page) {
    if (!cpus || !current)
        return false;
    const nvmx *cur = &current->vmcs;
    for (unsigned i = 0; i < cpu_count; ++i) {
        const nvmx *o = &cpus[i].vmcs;
        if (o != cur && o->root &&
            (page == o->on_region || (o->active && page == o->current) ||
             vmx_nested_find_parked(const_cast<nvmx *>(cpus[i].parked_vmcs), NESTED_PARKED_VMCS, page) != nullptr)) {
            return true;
        }
    }
    return false;
}

struct vmx_nested_insn_io syle_vm_nested_build_insn_io(const struct syle_nested_config *cfg) {
    vmx_nested_insn_io io{};
    if (!cfg || !cfg->current || !*cfg->current)
        return io;
    nested_l1_context *ctx = *cfg->current;
    io.ctx = const_cast<syle_nested_config *>(cfg);
    io.vmcs = &ctx->vmcs;
    io.parked_vmcs = ctx->parked_vmcs;
    io.parked_count = NESTED_PARKED_VMCS;
    io.last_field = &ctx->last_field;
    io.vmx_ops_counter = &ctx->irq0_cost.vmx_ops;
    io.caps = syle_vm_nested_build_caps(cfg);
    io.l1_vmxe_active = ctx->l1_mode && ((ctx->l1_mode->cr4 & 0x2000u) != 0u);
    io.l1_ia32e = ctx->l1_mode && ctx->l1_mode->ia32e;
    io.l1_pic_active = cfg->l1_pic_active;
    io.vmcs_read = cfg->vmcs_read ? nested_fwd_vmcs_read : nullptr;
    io.vmcs_write = cfg->vmcs_write ? nested_fwd_vmcs_write : nullptr;
    io.gpr_read = cfg->gpr_read ? nested_fwd_gpr_read : nullptr;
    io.gpr_write = cfg->gpr_write ? nested_fwd_gpr_write : nullptr;
    io.cs_identity = cfg->cs_identity ? nested_fwd_cs_identity : nullptr;
    io.fetch_insn = cfg->fetch_insn ? nested_fwd_fetch_insn : nullptr;
    io.translate_gva = cfg->translate_gva ? nested_fwd_translate_gva : nullptr;
    io.ram_range = cfg->ram_range ? nested_fwd_ram_range : nullptr;
    io.read_ram = cfg->read_ram ? nested_fwd_read_ram : nullptr;
    io.write_ram = cfg->write_ram ? nested_fwd_write_ram : nullptr;
    io.other_cpu_owns_region = nested_check_other_cpu_owns;
    return io;
}

bool syle_nested_reset_shadow_all(const struct syle_nested_config *cfg) {
    if (!cfg || !cfg->cpus)
        return false;
    const vmx_nested_glue g = syle_vm_nested_build_glue(cfg);
    for (unsigned id = 0; id < cfg->cpu_count; ++id) {
        if (!vmx_nested_glue_reset_shadow(&g, &cfg->cpus[id]))
            return false;
    }
    return true;
}

void syle_nested_drop_all(const struct syle_nested_config *cfg, bool keep_suspended) {
    if (!cfg || !cfg->enabled)
        return;
    const vmx_nested_glue g = syle_vm_nested_build_glue(cfg);
    vmx_nested_glue_drop_all(&g, keep_suspended);
}

bool syle_nested_reentry_event(const struct syle_nested_config *cfg, struct nested_l1_context *ctx) {
    if (!cfg || !ctx)
        return false;
    const vmx_nested_glue g = syle_vm_nested_build_glue(cfg);
    return vmx_nested_glue_reentry_event(&g, ctx);
}

enum syle_nested_status syle_nested_handle_insn(const struct syle_nested_config *cfg, uint32_t reason,
                                                uint64_t rip, uint32_t insn_len, uint64_t qualification,
                                                uint64_t rflags) {
    if (!cfg)
        return SYLE_NESTED_FAULT;
    const vmx_nested_glue glue = syle_vm_nested_build_glue(cfg);
    vmx_nested_insn_io io = syle_vm_nested_build_insn_io(cfg);
    io.execution = &glue;
    return vmx_nested_glue_handle_insn(&io, reason, rip, insn_len, qualification, rflags);
}

enum syle_nested_status syle_nested_handle_msr(const struct syle_nested_config *cfg, uint32_t msr, bool write,
                                               uint64_t *value) {
    if (!cfg)
        return SYLE_NESTED_FAULT;
    const vmx_nested_insn_io io = syle_vm_nested_build_insn_io(cfg);
    return vmx_nested_glue_handle_msr(&io, msr, write, value);
}

enum syle_nested_status syle_nested_enter_l2_slice(const struct syle_nested_config *cfg, uint64_t *consumed) {
    if (!cfg)
        return SYLE_NESTED_FAULT;
    const vmx_nested_glue g = syle_vm_nested_build_glue(cfg);
    return vmx_nested_glue_enter_l2_slice(&g, consumed);
}

bool syle_nested_bind_ops(struct vmx_nested_engine *engine, struct syle_nested_binding *binding, bool smp,
                          struct syle_nested_ops *ops) {
    if (!engine || !binding || !binding->snapshot || !ops)
        return false;
    vmx_nested_host_hooks hooks{};
    hooks.ctx = binding;
    hooks.handle_insn = nested_bound_handle_insn;
    hooks.handle_msr = nested_bound_handle_msr;
    hooks.enter_l2_slice = smp ? nested_bound_enter_l2_slice : nullptr;
    hooks.quiesce = nested_bound_quiesce;
    hooks.release = nested_bound_release;
    return vmx_nested_glue_bind(engine, &hooks, smp, ops);
}

bool syle_nested_rdtsc_fields(const struct vmx_nested_rdtsc_result *res, uint64_t *cs,
                              uint64_t *sample_tsc, uint64_t *offset, uint64_t *value) {
    if (!res || !cs || !sample_tsc || !offset || !value)
        return false;
    *cs = res->cs;
    *sample_tsc = res->sample_tsc;
    *offset = res->offset;
    *value = res->value;
    return true;
}

uint64_t syle_nested_context_page(const struct nested_l1_context *ctx) {
    return ctx ? ctx->cpu.page : 0u;
}

unsigned syle_nested_context_index(const struct nested_l1_context *base,
                                   const struct nested_l1_context *cur) {
    if (!base || !cur || cur < base)
        return ~0u;
    return static_cast<unsigned>(cur - base);
}

bool syle_nested_context_take_pause_backoff(struct nested_l1_context *base, unsigned id) {
#if NESTED_L1_CPUS > 2
    if (!base || !base[id].pause_backoff)
        return false;
    --base[id].pause_backoff;
    return true;
#else
    (void)base;
    (void)id;
    return false;
#endif
}

bool syle_nested_context_is_suspended(const struct nested_l1_context *base, unsigned id) {
    return base && base[id].entry.suspended;
}

}  // extern "C"
