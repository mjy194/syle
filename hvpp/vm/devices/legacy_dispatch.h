#ifndef SYLE_VM_DEVICES_LEGACY_DISPATCH_H
#define SYLE_VM_DEVICES_LEGACY_DISPATCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "legacy_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

    struct firmware_memory;
    struct firmware_vcpu_execution;
    struct vm_device_state;
    struct syle_uart_io;
    struct syle_pic_io;
    struct ftsc_state;
    struct syle_bsp_clock_sync_ops;

    struct syle_legacy_dispatch {
            struct firmware_memory *memory;
            struct firmware_vcpu_execution *cpu;
            struct vm_device_state *devices;
            const struct syle_uart_io *uart;
            const struct syle_pic_io *pic;
            struct ftsc_state *tsc;
            const struct syle_bsp_clock_sync_ops *clock;
            syle_legacy_irq_line irq_line;
    };

    bool syle_legacy_dispatch_io(const struct syle_legacy_dispatch *, uint64_t primary_caps, bool intercept_db,
                                 uint64_t rip, uint64_t qualification, unsigned length, uint64_t flags);
#ifdef __cplusplus
}
#endif

#endif
