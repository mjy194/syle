#ifndef SYLE_VM_DEVICES_LEGACY_DISPATCH_H
#define SYLE_VM_DEVICES_LEGACY_DISPATCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

    struct firmware_memory;
    struct firmware_vcpu_execution;
    struct vm_device_state;
    struct syle_uart_io;
    struct syle_pic_io;

    struct syle_legacy_dispatch {
            void *ctx;
            struct firmware_memory *memory;
            struct firmware_vcpu_execution *cpu;
            struct vm_device_state *devices;
            const struct syle_uart_io *uart;
            const struct syle_pic_io *pic;
            bool (*scalar)(uint64_t, unsigned, const uint8_t *, unsigned);
            bool (*clock_sync)(void *);
            bool (*tick)(void *);
    };

    bool syle_legacy_dispatch_io(const struct syle_legacy_dispatch *, uint64_t primary_caps, bool intercept_db,
                                 uint64_t rip, uint64_t qualification, unsigned length, uint64_t flags);
#ifdef __cplusplus
}
#endif

#endif
