#ifndef SYLE_BOOT_UEFI_MACHINE_H
#define SYLE_BOOT_UEFI_MACHINE_H

#include <stdbool.h>
#include <stdint.h>

#include "../vm/vm_profile.h"

#ifdef __cplusplus
    extern "C" {
#endif

    struct ffc_state;

    enum syle_uefi_step_status {
        SYLE_UEFI_STEP_CONTINUE = 0,
        SYLE_UEFI_STEP_PAUSE_SPIN,
        SYLE_UEFI_STEP_POWERED_OFF,
        SYLE_UEFI_STEP_RESET_REQUESTED,
        SYLE_UEFI_STEP_FAULTED,
        SYLE_UEFI_STEP_YIELDED
    };

    enum syle_uefi_machine_phase {
        SYLE_UEFI_PHASE_IDLE = 0,
        SYLE_UEFI_PHASE_CONFIGURED,
        SYLE_UEFI_PHASE_RUNNING,
        SYLE_UEFI_PHASE_QUIESCED,
        SYLE_UEFI_PHASE_POWERED_OFF,
        SYLE_UEFI_PHASE_RESET_REQUESTED,
        SYLE_UEFI_PHASE_FAULTED
    };

    struct syle_uefi_machine_config {
        struct syle_vm_profile profile;
        uint32_t vcpu_count;
        uint64_t generation;
        bool nested_enabled;
        bool passthrough_enabled;
        bool allow_warm_reset;
    };

    /* Management-owner calls are serialized; callbacks do not reenter lifecycle APIs. */
    /* C ABI bridge to the singleton freestanding C++20 syle::boot::uefi_machine coordinator. */
    bool syle_uefi_machine_configure(void *ctx, bool (*run_round)(void *ctx, int *out_status),
                                     bool (*quiesce_all)(void *ctx), bool (*flush_storage)(void *ctx),
                                     bool (*release_all)(void *ctx));
    bool syle_uefi_machine_start(void);
    int syle_uefi_machine_step(uint32_t owner_cpu);
    bool syle_uefi_machine_quiesce(void);
    bool syle_uefi_machine_shutdown(void);
    bool syle_uefi_machine_reap(void);
    bool syle_uefi_machine_configure_ex(const struct syle_uefi_machine_config *cfg,
                                        void *ctx, bool (*run_round)(void *ctx, int *out_status),
                                        bool (*quiesce_all)(void *ctx), bool (*flush_storage)(void *ctx),
                                        bool (*release_all)(void *ctx));
    /* False before configuration or after reap; out is left unchanged. */
    bool syle_uefi_machine_get_config(struct syle_uefi_machine_config *out);
    enum syle_uefi_machine_phase syle_uefi_machine_get_phase(void);
    /* Call between execution rounds. A failed flush faults the current machine. */
    bool syle_uefi_machine_flush_storage(void);
    /* Optional one-shot fw_cfg initialization before START; callback failure faults the machine. */
    bool syle_uefi_machine_assemble_platform(struct ffc_state *fwcfg, uint64_t ram_size,
                                             bool (*init_profile)(struct ffc_state *, uint64_t, unsigned,
                                                                  enum syle_acpi_profile));
    bool syle_uefi_machine_is_platform_assembled(void);

#ifdef __cplusplus
    }
#endif
#endif /* SYLE_BOOT_UEFI_MACHINE_H */
