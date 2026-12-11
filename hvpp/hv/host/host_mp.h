#ifndef SYLE_HV_HOST_MP_H
#define SYLE_HV_HOST_MP_H
#include "../../../hv/core/firmware_host_pool.h"
#include "../abi/cpu_abi.h"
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

    /* Active indices are distinct physical lanes. Always join all submitted
     * lanes even if local execution or a remote completion failed. */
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
    uint32_t fmp_lapic_id(void);
    uint64_t fmp_tsc(void);
    bool fmp_faulted(struct fmp_cpu *);
    bool fmp_idle(const struct fmp_cpu *);
    void fmp_submit(struct fmp_cpu *, enum fmp_operation, uint64_t, uint64_t);
    bool fmp_wait(struct fmp_cpu *);
    void fmp_calibrate_tsc(unsigned);
    void fmp_report(void);
    bool fmp_quiescent(void);
    bool fmp_invalidate_root(uint64_t);
    uint64_t fmp_wait_ticks(void);
    void fmp_reset_wait(void);
    uint64_t fmp_overlap(const struct lvn_context *, const struct lvn_context *, uint64_t);
    bool fmp_read_lane(uint32_t, uint64_t *, const uint64_t *);
    bool fmp_write_lane(uint32_t, uint64_t, uint64_t *);
    bool syle_hmp_owner_switch(unsigned owner, uint64_t from, uint64_t to);
    bool syle_hmp_owner_write(unsigned owner, uint32_t field, uint64_t value);
    bool syle_hmp_owner_invept(unsigned owner, uint64_t eptp);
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
#ifdef SYLE_HOST_PARALLEL
    inline unsigned owner(unsigned vcpu_id) noexcept { return fmp_owner(vcpu_id); }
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
