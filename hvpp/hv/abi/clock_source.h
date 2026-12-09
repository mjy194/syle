#ifndef SYLE_HV_CLOCK_SOURCE_H
#define SYLE_HV_CLOCK_SOURCE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
    extern "C" {
#endif

#define LHC_HZ UINT64_C(1193182)
#define LHC_LIMIT (UINT64_MAX / UINT64_C(1000))

    /* Pure host monotonic clock source & sample types (zero VM/device dependency). */
    struct lhc_source {
            uint64_t hz, epoch;
            uint32_t cpu;
            bool verified, invariant;
    };

    struct lhc_sample {
            uint64_t tsc, epoch;
            uint32_t cpu;
    };

    struct lhc_clock {
            struct lhc_source source;
            uint64_t last_tsc, tick, fraction, max_gap;
            bool ready, running;
    };

    struct lhcr_source {
            struct lhc_source properties;
            uint64_t max_gap;
            void *ctx;
            bool (*sample)(void *, struct lhc_sample *);
    };

#ifdef __cplusplus
    }
#endif
#endif /* SYLE_HV_CLOCK_SOURCE_H */
