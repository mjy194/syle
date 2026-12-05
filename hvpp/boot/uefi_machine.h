#ifndef SYLE_BOOT_UEFI_MACHINE_H
#define SYLE_BOOT_UEFI_MACHINE_H

#include <stdbool.h>
#include <stdint.h>

#include "../vm/vm_profile.h"

#ifdef __cplusplus
    extern "C" {
#endif

    struct ffc_state;

    struct syle_uefi_machine_config {
        struct syle_vm_profile profile;
        uint32_t vcpu_count;
        uint64_t generation;
        bool nested_enabled;
        bool passthrough_enabled;
        bool allow_warm_reset;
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
    bool syle_uefi_machine_quiesce(void);
    bool syle_uefi_machine_flush_storage(void);
    /* Failure retains ownership for an explicit retry. */
    bool syle_uefi_machine_reap(void);

#ifdef __cplusplus
    }
#endif
#endif /* SYLE_BOOT_UEFI_MACHINE_H */
