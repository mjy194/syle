#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../hv/host_lane.h"
#include "../hv/instance.h"
#include "../vm/uefi_round_driver.h"
#include "../vm/vm_profile.h"
#include "uefi_control_state.h"

#ifdef __cplusplus
extern "C" {
#endif

#include "../../hv/linux_host_clock_runtime.h"

    struct ffc_state;

    enum syle_storage_backend
#ifdef __cplusplus
        : unsigned
#endif
    {
        SYLE_STORAGE_LEGACY_VIRTIO = 0,
        SYLE_STORAGE_PASSTHROUGH_NVME = 1,
    };

    struct syle_uefi_machine_config {
        struct syle_vm_profile profile;
        uint32_t vcpu_count;
        uint64_t generation;
        bool nested_enabled;
        bool passthrough_enabled;
        bool allow_warm_reset;
        enum syle_storage_backend storage_backend;
    };

    /* Management-owner calls are serialized; callbacks must not reenter Machine operations. */
    bool syle_uefi_machine_configure(const struct syle_uefi_machine_config *cfg, void *ctx,
                                     bool (*quiesce_all)(void *ctx), bool (*flush_storage)(void *ctx),
                                     bool (*release_all)(void *ctx));
    /* One-shot fw_cfg initialization, before the VMM admits execution. */
    bool syle_uefi_machine_assemble_platform(struct ffc_state *fwcfg, uint64_t ram_size,
                                             bool (*init_profile)(struct ffc_state *, uint64_t, unsigned,
                                                                  enum syle_acpi_profile));
    bool syle_uefi_machine_is_configured(void);
    bool syle_uefi_machine_is_platform_assembled(void);
    bool syle_uefi_machine_is_faulted(void);
    /* False before configuration or after reap; out is left unchanged. */
    bool syle_uefi_machine_get_config(struct syle_uefi_machine_config *out);
    /* Assembly-time selection by the serialized management owner, before guest entry. */
    bool syle_uefi_machine_select_storage(enum syle_storage_backend backend);
    enum syle_storage_backend syle_uefi_machine_storage_backend(void);
    bool syle_uefi_machine_quiesce(void);
    bool syle_uefi_machine_flush_storage(void);
    /* Failure retains ownership for an explicit retry. */
    bool syle_uefi_machine_reap(void);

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
bool syle_umach_install(void);
bool syle_uefi_machine_install(void); /* Legacy C ABI. */
bool syle_uefi_control_resume(struct syle_uefi_control_io *, uint64_t *);
int syle_uefi_control_prepare(struct syle_uefi_control_io *, uint64_t profile);
void syle_uefi_control_retire(struct syle_uefi_control_io *);
bool syle_uefi_control_configure(struct syle_uefi_control_io *);
int syle_uefi_control_run(struct syle_uefi_control_io *, bool resuming);
int syle_uefi_control_stop(struct syle_uefi_control_io *);
bool syle_uefi_control_reap(struct syle_uefi_control_io *);

uint64_t syle_managed_hash(uint64_t h, const void *data, size_t len);

bool syle_managed_hash_vmcs_fields(uint64_t h, const uint32_t *fields, size_t count, void *ctx,
                                   bool (*vmread)(void *ctx, uint32_t field, uint64_t *value), uint64_t *out);

bool syle_managed_clock_sample_ns(const struct lhcr_source *src, uint64_t *out);

#ifdef __cplusplus
}
#endif
