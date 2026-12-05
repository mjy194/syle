#ifndef SYLE_VM_BSP_CLOCK_H
#define SYLE_VM_BSP_CLOCK_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

    struct fct_state;
    struct firmware_vcpu_execution;
    struct ftsc_state;
    struct fpm_state;
    struct lhcr_source;

    struct syle_bsp_clock_sync_ops {
            struct lhcr_source *source;
            uint64_t domain;
            bool irq_runtime_active;
            bool (*irq_identity)(void);
            bool (*observation_start)(void);
            void (*observation_finish)(void);
            void (*trace_text)(const char *);
            void (*trace_hex)(uint64_t);
    };

    /* The platform passes its host sampler and optional faster reference-clock startup. */
    bool syle_bsp_clock_init(struct fct_state *, struct lhcr_source *, bool (*open)(struct lhcr_source *),
                             bool (*start_reference)(struct lhcr_source *, uint64_t));
    bool syle_bsp_tsc_source_ready(const struct ftsc_state *, const struct lhcr_source *);
    bool syle_bsp_clock_sync(struct firmware_vcpu_execution *, struct ftsc_state *, struct fpm_state *,
                             const struct syle_bsp_clock_sync_ops *);
#ifdef __cplusplus
}
#endif

#endif
