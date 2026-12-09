#ifndef SYLE_HV_HOST_POOL_RESOURCES_H
#define SYLE_HV_HOST_POOL_RESOURCES_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C++" {
extern "C" {
#endif

struct syle_host_pool_state {
    uint64_t baseline_pages;
    bool resources_started, resources_ready;
};

struct syle_host_pool_ops {
    void *ctx;
    void (*enter)(void *);
    void (*leave)(void *);
    uint64_t (*allocated_pages)(void *);
    bool (*reset_bsp_closed)(void *);
    bool (*bind_and_open_bsp)(void *);
    bool (*acquire_ap)(void *, unsigned);
    bool (*ap_needs_close)(void *, unsigned);
    bool (*close_ap)(void *, unsigned);
    bool (*close_bsp)(void *);
};

/* Caller serializes access and excludes live VM ownership. AP IDs are [1, cpu_count). */
int syle_host_pool_acquire_cpus(struct syle_host_pool_state *, const struct syle_host_pool_ops *, unsigned cpu_count);
/* A failed release retains the baseline and started state for retry. */
int syle_host_pool_release_cpus(struct syle_host_pool_state *, const struct syle_host_pool_ops *, unsigned cpu_count);


#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
namespace syle {
    int host_pool_acquire_cpus(syle_host_pool_state &, const syle_host_pool_ops &, unsigned cpu_count) noexcept;
    int host_pool_release_cpus(syle_host_pool_state &, const syle_host_pool_ops &, unsigned cpu_count) noexcept;
}
}
#endif /* __cplusplus */

#endif
