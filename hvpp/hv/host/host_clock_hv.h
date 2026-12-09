#ifndef SYLE_HV_HOST_CLOCK_HV_H
#define SYLE_HV_HOST_CLOCK_HV_H

#include "../abi/clock_source.h"

#ifdef __cplusplus
extern "C" {
#endif

struct lhch_ops {
    void *ctx;
    bool (*cpuid)(void *, uint32_t, uint32_t[4]);
    bool (*reference)(void *, uint64_t *);
};

/* Explicit Hyper-V interface profile only; never a physical-host fallback. */
struct lhch_context {
    struct lhch_ops ops;
    uint32_t cpu;
    uint64_t epoch;
    bool admitted;
};

bool lhch_admit(struct lhch_context *, const struct lhch_ops *, uint64_t, struct lhcr_source *);
bool linux_host_clock_native_source(struct lhcr_source *);
bool linux_host_clock_native_tsc_scale(uint64_t *scale_out);

#ifdef __cplusplus
}
#endif
#endif /* SYLE_HV_HOST_CLOCK_HV_H */
