#ifndef SYLE_HV_HOST_MP_H
#define SYLE_HV_HOST_MP_H
#include "../../hv/core/firmware_host_pool.h"
#ifdef __cplusplus
extern "C" {
#endif
    struct syle_boot_info;
    struct fmp_cpu;
    struct lvn_context;

    /* VM-side boundary for commands that must access a live vCPU or its backing. */
    struct syle_host_mp_ops {
            const struct sg_memory_ops *memory;
            bool (*vm_command)(struct fmp_cpu *);
            void (*fatal)(void);
            void (*boot_mark)(const char *);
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
#endif
    int syle_host_mp_cpus(bool acquire, const struct sg_memory_ops *, struct lvn_context *, bool host_dirty,
                          void (*fatal)(void));
#ifdef __cplusplus
}
#endif
#endif
