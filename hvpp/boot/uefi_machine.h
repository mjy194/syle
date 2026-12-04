#ifndef SYLE_BOOT_UEFI_MACHINE_H
#define SYLE_BOOT_UEFI_MACHINE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
    extern "C" {
#endif

    enum syle_uefi_step_status {
        SYLE_UEFI_STEP_CONTINUE = 0,
        SYLE_UEFI_STEP_PAUSE_SPIN,
        SYLE_UEFI_STEP_POWERED_OFF,
        SYLE_UEFI_STEP_RESET_REQUESTED,
        SYLE_UEFI_STEP_FAULTED,
        SYLE_UEFI_STEP_YIELDED
    };

    /* C ABI bridge to the singleton freestanding C++20 syle::boot::uefi_machine coordinator. */
    bool syle_uefi_machine_configure(void *ctx, bool (*run_round)(void *ctx, int *out_status),
                                     bool (*quiesce_all)(void *ctx), bool (*flush_storage)(void *ctx),
                                     bool (*release_all)(void *ctx));
    bool syle_uefi_machine_start(void);
    int syle_uefi_machine_step(uint32_t owner_cpu);
    bool syle_uefi_machine_quiesce(void);
    bool syle_uefi_machine_shutdown(void);
    bool syle_uefi_machine_reap(void);

#ifdef __cplusplus
    }
#endif
#endif /* SYLE_BOOT_UEFI_MACHINE_H */
