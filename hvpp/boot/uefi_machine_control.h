#pragma once
#include "uefi_machine.h"
#include "uefi_control_state.h"
#include "../hv/host_lane.h"
#include "../hv/instance.h"
#include "../vm/uefi_round_driver.h"

#ifdef __cplusplus
extern "C" {
#endif

struct syle_uefi_control_profile {
    struct syle_uefi_machine_config machine;
    uint32_t lane_count;
};

/* All storage is VM-owner serialized. Provider/context outlive the binding. */
struct syle_uefi_control_io {
    /* First member: management and execution share one context identity. */
    struct syle_uefi_round_io round;
    void *ctx;
    struct firmware_control *state;
    struct syle_host_lane_access lane;
    struct hv_instance_resources resources;
    void *resource_context;
    bool (*ready)(void *);
    void (*installed)(void *);
    int (*prepare)(void *, uint64_t);
    int (*start)(void *);
    int (*release)(void *);
    int (*stop_in_host)(void *);
    void (*profile)(void *, struct syle_uefi_control_profile *);
    bool (*quiesce)(void *);
    bool (*flush)(void *);
    bool (*release_devices)(void *);
    bool (*drain)(void *);
    bool (*snapshot)(void *, uint64_t *);
    uint64_t (*entries)(void *);
    void (*stopped)(void *);
    void (*failure)(void *, unsigned);
    bool (*reserve)(void *, uint64_t, bool *retain_baseline, uint64_t *baseline);
    void (*prepare_started)(void *);
    bool (*activate)(void *);
    void (*prepare_failed)(void *);
    void (*prepare_complete)(void *);
};

struct syle_uefi_control_io *syle_uefi_control_provider(void);
bool syle_uefi_machine_install(void);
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
