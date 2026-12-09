#ifndef SYLE_HV_HOST_MP_H
#define SYLE_HV_HOST_MP_H
#include "../../../hv/core/firmware_host_pool.h"
#include "../abi/arch_state.h"
#ifdef __cplusplus
extern "C++" {
extern "C" {
#endif
    struct syle_boot_info;
    struct fmp_cpu;
    struct lvn_context;
    struct firmware_memory;
    struct nested_vmcs_batch;
    struct syle_hmp_guest_view {
            const struct firmware_memory *memory;
            struct lvn_context *native;
            struct lvs_state *state;
            struct lvs_ops *ops;
            uint64_t l1_page, l2_page, reset_rip;
            uint64_t *cached_fields;
            unsigned *cached_count;
            bool (*fast_enter)(void *);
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
    /* Active indices are distinct physical lanes. Always join all submitted
     * lanes even if local execution or a remote completion failed. */
    bool syle_hmp_run_group(struct syle_hmp_job *, unsigned, const struct syle_hmp_group_ops *);
    bool syle_hmp_capture_exit(uint64_t page, uint64_t current, bool entered, void *ctx,
                               bool (*read)(void *, uint32_t, uint64_t *),
                               uint64_t *reason, uint64_t *fields, unsigned *cached);
    uint64_t *syle_hmp_cached_field(uint64_t page, uint64_t current, uint64_t *, unsigned, uint32_t);

    /* VM-side boundary for commands that must access a live vCPU or its backing. */
    struct syle_host_mp_ops {
            const struct sg_memory_ops *memory;
            bool (*vm_command)(struct fmp_cpu *);
            void (*fatal)(void);
            void (*boot_mark)(const char *);
            bool (*describe)(unsigned id, uint64_t current, bool allow_fast, struct syle_hmp_guest_view *);
            enum lvs_result (*run_guest)(unsigned id, struct lvs_state *, const struct lvs_ops *);
            bool (*program_reset)(struct lvh_context *, uint64_t rsp, uint64_t rip);
            bool (*rebind_vmcs)(struct lvh_context *, const struct firmware_memory *, uint64_t rsp, uint64_t rip);
    };
#ifdef SYLE_HOST_PARALLEL
    bool syle_host_mp_start(const struct syle_boot_info *, const struct syle_host_mp_ops *);
    const char *firmware_managed_host_error(void);
    unsigned fmp_owner(unsigned);
    uint32_t fmp_lapic_id(void);
    uint64_t fmp_tsc(void);
    bool fmp_faulted(struct fmp_cpu *);
    bool fmp_idle(const struct fmp_cpu *);
    void fmp_submit(struct fmp_cpu *, enum fmp_operation, uint64_t, uint64_t);
    bool fmp_wait(struct fmp_cpu *);
    bool fmp_call(unsigned, enum fmp_operation, uint64_t, uint64_t);
    void fmp_calibrate_tsc(unsigned);
    void fmp_report(void);
    bool fmp_quiescent(void);
    bool fmp_invalidate_root(uint64_t);
    uint64_t fmp_wait_ticks(void);
    void fmp_reset_wait(void);
    uint64_t fmp_overlap(const struct lvn_context *, const struct lvn_context *, uint64_t);
    bool fmp_read_lane(uint32_t, uint64_t *, const uint64_t *);
    bool fmp_write_lane(uint32_t, uint64_t, uint64_t *);
    bool fmp_switch_lane(unsigned, uint64_t, uint64_t, bool);
    bool syle_hmp_owner_switch(unsigned owner, uint64_t from, uint64_t to);
    bool syle_hmp_owner_write(unsigned owner, uint32_t field, uint64_t value);
    bool syle_hmp_owner_invept(unsigned owner, uint64_t eptp);
    bool syle_hmp_open_lanes(unsigned guest_cpus, void (*log)(const char *), void (*number)(uint64_t));
    bool syle_hmp_release_page(unsigned id, uint64_t *page, unsigned *owner);
    bool syle_hmp_native_group(struct syle_hmp_job *, unsigned,
                                enum lvs_result (*local)(unsigned), bool (*safe)(void));
    bool syle_hmp_wait_entry(unsigned owner, enum lvs_result *, bool *);
    void syle_hmp_submit_entry(unsigned owner, unsigned vcpu, unsigned tag);
    bool syle_hv_vmcs_batch(struct nested_vmcs_batch *batch, bool write);
    bool syle_hv_invept(unsigned vcpu_id, uint64_t eptp);
    bool syle_hv_reset_lane(unsigned vcpu_id, uint64_t stack_top, uint64_t fallback_rip);
    enum lvs_result syle_hv_run_remote(struct lvs_state *state, const struct lvs_ops *ops,
                                       enum lvs_result (*local_run)(unsigned, struct lvs_state *,
                                                                    const struct lvs_ops *),
                                       void (*fatal)(void));
#endif
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
namespace syle::hv_runtime {
    bool run_group(syle_hmp_job *, unsigned, const syle_hmp_group_ops &) noexcept;

    uint64_t lane_uncertainty(unsigned lane) noexcept;
    void record_lane_overlap(unsigned lane, uint64_t ticks, bool nested) noexcept;
    void record_group_overlap(bool nested) noexcept;

    bool invalidate_root(uint64_t root) noexcept;
    bool read_lane(unsigned lane, uint32_t field, uint64_t &value) noexcept;
    bool write_lane(unsigned lane, uint32_t field, uint64_t value) noexcept;

    // Native root resource transitions; guest teardown admission stays outside HV.
    int host_cpus(bool acquire, const sg_memory_ops &, lvn_context &, bool host_dirty, void (*fatal)()) noexcept;
#ifdef SYLE_HOST_PARALLEL
    inline unsigned owner(unsigned vcpu_id) noexcept { return fmp_owner(vcpu_id); }
    inline bool switch_lane(unsigned vcpu_id, uint64_t from, uint64_t to, bool nested) noexcept {
        return fmp_switch_lane(vcpu_id, from, to, nested);
    }
    bool vmcs_batch(nested_vmcs_batch *batch, bool write) noexcept;
    bool invept(unsigned vcpu_id, uint64_t eptp) noexcept;
    bool reset_lane(unsigned vcpu_id, uint64_t stack_top, uint64_t fallback_rip) noexcept;
    lvs_result run_remote(lvs_state &state, const lvs_ops &ops,
                          lvs_result (*local_run)(unsigned, lvs_state *, const lvs_ops *),
                          void (*fatal)()) noexcept;
#endif
}  // namespace syle::hv_runtime
}
#endif /* __cplusplus */

#endif
