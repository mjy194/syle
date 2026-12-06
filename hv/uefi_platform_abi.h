#ifndef SYLE_UEFI_PLATFORM_ABI_H
#define SYLE_UEFI_PLATFORM_ABI_H

#include <stdbool.h>
#include <stdint.h>

#include "../hvpp/vm/vm_profile.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Transitional C ABI for the boot/profile adapter, not the public Machine API. */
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
#ifdef __cplusplus
        bool msr_bmp{}, high_ram{}, tsc_sync{}, s5_menu{};
#else
        bool msr_bmp, high_ram, tsc_sync, s5_menu;
#endif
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

#ifdef __cplusplus
}
#endif

#endif
