#ifndef SYLE_HV_HOST_POOL_RESOURCES_H
#define SYLE_HV_HOST_POOL_RESOURCES_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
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

struct sg_memory_ops;
struct lvn_context;
struct syle_host_pool_admission {
    const void *owner;
    bool owned, host_dirty;
    const struct sg_memory_ops *memory;
    struct lvn_context *native;
    void (*fatal)(void);
    int (*cpu_resources)(bool, const struct sg_memory_ops *, struct lvn_context *, bool, void (*)(void));
};
/* The instance may only acquire or release its own host pool outside VM ownership. */
int syle_host_pool_change_resources(const struct syle_host_pool_admission *, const void *, bool acquire);

#ifdef __cplusplus
}
#endif
#endif
