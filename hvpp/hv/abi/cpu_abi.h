#ifndef SYLE_HV_CPU_ABI_H
#define SYLE_HV_CPU_ABI_H
#include "arch_state.h"

#ifdef __cplusplus
    extern "C" {
#endif

    struct hv_msr_slot {
            uint32_t msr, reserved;
            uint64_t value;
    };

    struct hv_msr_lists {
            struct hv_msr_slot guest[LVS_MSR_COUNT], host[LVS_MSR_COUNT];
    };
    /* Internal language boundary; the lvs_* declarations live in vm/vcpu/state.h. */
    bool syle_hvcpu_init(struct lvs_state *);
    enum lvs_result syle_hvcpu_run(struct lvs_state *, const struct lvs_ops *);
    bool syle_hvcpu_restore_host(struct lvs_state *, const struct lvs_ops *);
    enum lvs_result syle_hvcpu_run_raw(struct lvs_state *, const struct lvs_ops *);
    struct sg_memory_ops;
    struct lvn_context;
    struct lvh_context;
    struct lvh_ops;
    struct lvp_caps;
    struct lvp_plan;

    struct syle_hv_guest_binding {
            const void *context;
            uint64_t eptp;
            bool (*owns_page)(const void *, uint64_t);
            bool (*prepare)(const void *, const struct lvp_caps *, struct lvp_plan *);
    };

    enum { SYLE_HMP_MAX_LANES = 128, SYLE_HMP_EXIT_FIELDS = 26 };

    struct syle_hmp_job {
            bool active;
            bool valid_exit;
            unsigned vcpu;
            unsigned tag;
            enum lvs_result result;
    };

    struct syle_hmp_group_ops {
            void *ctx;
            void (*submit)(void *, unsigned owner, unsigned vcpu, unsigned tag);
            bool (*local)(void *, unsigned vcpu, enum lvs_result *, bool *);
            bool (*join)(void *, unsigned owner, enum lvs_result *, bool *);
            bool (*safe)(void *);
    };

    bool syle_hv_read_lane(uint32_t, uint32_t, uint64_t *);
    bool syle_hv_write_lane(uint32_t, uint32_t, uint64_t);
    unsigned syle_hv_selected_vcpu(void);
    uint32_t syle_hv_selected_lane(void);
    uint8_t syle_hv_timer_shift(void);
    void syle_hv_cr4_fixed(uint64_t *fixed0, uint64_t *fixed1);
    bool syle_hmp_run_group(struct syle_hmp_job *, unsigned, const struct syle_hmp_group_ops *);

    struct cpu_exit_snapshot;
    bool syle_lvn_context_ready(const struct lvn_context *);
    void syle_lvn_native_ptrs(struct lvn_context *, uint64_t **gpr_out, uint32_t **resume_out);
    bool syle_lvn_has_osxsave(const struct lvn_context *);
    bool syle_lvn_read_reg(const struct lvn_context *, enum cpu_register, uint64_t *out);
    bool syle_lvn_write_reg(struct lvn_context *, enum cpu_register, uint64_t value);
    void syle_lvn_invalidate_exit(struct lvn_context *);
    bool syle_lvn_read_exit(const struct lvn_context *, struct cpu_exit_snapshot *out);
    bool syle_lvn_peek_xcr0_dirty(const void *native_ctx, uint64_t *out_xcr0);
    void syle_lvn_clear_xcr0_dirty(void *native_ctx);
    void syle_lvn_mirror_xcr0(void *native_ctx, uint64_t xcr0);
    bool lvn_bind(struct lvn_context *, struct lvs_ops *);
    extern volatile uint64_t lvn_armed_rip;
    bool syle_hv_session_open(struct lvh_context *, const struct lvh_ops *,
                              const struct syle_hv_guest_binding *, uint64_t rsp, uint64_t rip);
    bool syle_hv_session_rebind(struct lvh_context *, const struct syle_hv_guest_binding *,
                                uint64_t rsp, uint64_t rip);
    bool syle_hv_session_refresh_host(struct lvh_context *);
    bool syle_hv_session_rebind_borrowed(struct lvh_context *, const struct syle_hv_guest_binding *,
                                         uint64_t rsp, uint64_t rip, uint64_t borrowed_vmcs_pa);
    bool syle_vmx_backend_owns_vmcs_page(uint64_t vmcs_pa);
#ifdef SYLE_HOST_PARALLEL
    enum fmp_operation {
            FMP_ACQUIRE,
            FMP_OPEN,
            FMP_CLOSE,
            FMP_READ,
            FMP_WRITE,
            FMP_SWITCH,
            FMP_CLEAR,
            FMP_INVEPT,
            FMP_SHOOTDOWN,
            FMP_RESET,
            FMP_TSC,
            FMP_BIND_VCPU,
#ifdef SYLE_NESTED_VMX
            FMP_READ_BATCH,
            FMP_WRITE_BATCH,
#endif
            FMP_RELEASE_VMCS,
            FMP_CALLBACK,
            FMP_RUN
    };
    unsigned fmp_owner(unsigned);
    bool fmp_call(unsigned, enum fmp_operation, uint64_t, uint64_t);
    bool fmp_switch_lane(unsigned, uint64_t, uint64_t, bool);
    bool syle_hmp_open_lanes(unsigned guest_cpus, void (*log)(const char *), void (*number)(uint64_t));
    bool syle_hmp_release_page(unsigned id, uint64_t *page, unsigned *owner);
    bool syle_hmp_native_group(struct syle_hmp_job *, unsigned,
                               enum lvs_result (*local)(unsigned), bool (*safe)(void));
    bool syle_hmp_wait_entry(unsigned owner, enum lvs_result *, bool *);
    void syle_hmp_submit_entry(unsigned owner, unsigned vcpu, unsigned tag);
#endif
    enum lvs_result syle_vcpu_run_with(struct lvs_state *, const struct lvs_ops *, void *,
                                       enum lvs_result (*)(void *, struct lvs_state *, const struct lvs_ops *));
#ifdef __cplusplus
    }
namespace syle::hv_runtime {
    bool run_group(syle_hmp_job *, unsigned, const syle_hmp_group_ops &) noexcept;
    uint64_t lane_uncertainty(unsigned lane) noexcept;
    void record_lane_overlap(unsigned lane, uint64_t ticks, bool nested) noexcept;
    void record_group_overlap(bool nested) noexcept;
    uint64_t hp_overlap_ticks(uint64_t e0, uint64_t x0, uint64_t e1, uint64_t x1, uint64_t unc) noexcept;

    bool invalidate_root(uint64_t root) noexcept;
    bool read_lane(unsigned lane, uint32_t field, uint64_t &value) noexcept;
    bool write_lane(unsigned lane, uint32_t field, uint64_t value) noexcept;
    int host_cpus(bool acquire, const sg_memory_ops &, lvn_context &, bool host_dirty, void (*fatal)()) noexcept;
    uint32_t current_pcpu() noexcept;
    uint8_t call_on_pcpu(uint32_t target_pcpu, bool (*fn)(void *) noexcept, void *fn_ctx, uint64_t token) noexcept;
    bool is_call_retired(uint32_t target_pcpu, uint64_t token) noexcept;
#ifdef SYLE_HOST_PARALLEL
    inline bool switch_lane(unsigned vcpu_id, uint64_t from, uint64_t to, bool nested) noexcept {
        return fmp_switch_lane(vcpu_id, from, to, nested);
    }
#endif
}  // namespace syle::hv_runtime
#endif

#endif
