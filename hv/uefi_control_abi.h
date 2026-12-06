#ifndef SYLE_UEFI_CONTROL_ABI_H
#define SYLE_UEFI_CONTROL_ABI_H

#include "uefi_platform_abi.h"
#include "../hvpp/hv/host_lane.h"
#include "../hvpp/hv/instance.h"
#include "../hvpp/vm/uefi_round_driver.h"
#include "../hvpp/mach/uefi_control_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Internal legacy composition binding; C++ clients include umach.hpp. */
struct syle_uefi_control_profile {
    struct syle_uefi_machine_config machine;
    uint32_t lane_count;
};

struct syle_mach_profile;
bool syle_uefi_project_profile(struct syle_uefi_control_profile *, const struct syle_mach_profile *,
                               unsigned vcpus, unsigned lanes, bool nested);

struct syle_machine_control;
struct firmware_memory;
struct frfb_state;

/* All storage is VM-owner serialized. Provider/context outlive the binding. */
struct syle_uefi_control_io {
    /* First member: management and execution share one context identity. */
    struct syle_uefi_round_io round;
    void *ctx;
    struct firmware_control *state;
    const struct sg_memory_ops *memory_ops;
    struct lvn_context *bsp_native;
    const bool *bsp_host_dirty;
    void (*fatal)(void);
    /* Borrowed live data (active_vcpus is null for a fixed-count profile). */
    const uint8_t *const *disk_seed;
    const unsigned *active_vcpus;
    const bool *nested_enabled;
    unsigned lane_capacity, default_vcpus;
    void (*installed)(void *);
    const struct syle_machine_control *machine;
    int (*start)(void *);
    void (*drop_nested)(bool keep_suspended);
    bool (*present_final)(struct firmware_memory *, const struct frfb_state *, uint64_t, bool);
    void (*block_job)(void *);
    bool (*snapshot)(void *, uint64_t *);
    void (*stopped)(void *);
    void (*failure)(void *, unsigned);
    bool (*reserve)(void *, uint64_t, bool *retain_baseline, uint64_t *baseline);
    void (*prepare_started)(void *);
    bool (*activate)(void *);
    void (*prepare_failed)(void *);
    void (*prepare_complete)(void *);
};

struct syle_uefi_control_io *syle_uefi_control_provider(void);
bool syle_umach_install(void);
bool syle_uefi_machine_install(void); /* Legacy C ABI. */
bool syle_uefi_control_resume(struct syle_uefi_control_io *, uint64_t *);
int syle_uefi_control_prepare(struct syle_uefi_control_io *, uint64_t profile);
void syle_uefi_control_retire(struct syle_uefi_control_io *);
bool syle_uefi_control_configure(struct syle_uefi_control_io *);
int syle_uefi_control_run(struct syle_uefi_control_io *, bool resuming);
int syle_uefi_control_stop(struct syle_uefi_control_io *);
bool syle_uefi_control_reap(struct syle_uefi_control_io *);

#ifdef __cplusplus
}
#endif

#endif
