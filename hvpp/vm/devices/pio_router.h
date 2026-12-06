#ifndef SYLE_PIO_ROUTER_H
#define SYLE_PIO_ROUTER_H
#include <stddef.h>

#include "../vcpu/instructions.h"
#include "legacy_runtime.h"

#ifdef __cplusplus
    extern "C" {
#endif

    enum vm_pio_device {
        VM_PIO_RESET,
        VM_PIO_PS2,
        VM_PIO_UART_STRING,
        VM_PIO_UART,
        VM_PIO_PIT2,
        VM_PIO_RTC,
        VM_PIO_IMCR,
        VM_PIO_POST,
        VM_PIO_PIC,
        VM_PIO_PASSTHROUGH,
        VM_PIO_CONFIG_PROBE,
        VM_PIO_DISK,
        VM_PIO_DISK_CONFIG,
        VM_PIO_CONSOLE_CONFIG,
        VM_PIO_PASSTHROUGH_CONFIG,
        VM_PIO_PCI_PM
    };

    struct vm_pio_request {
            const struct cpu_instruction *instruction;
            unsigned port;
            uint8_t bytes[15];
            size_t count;
            uint64_t cs, flags, blocking, pending;
    };

    struct vm_pio_pci_route {
            uint32_t address;
            enum vm_pio_device device;
    };

    struct syle_uefi_pio;
    struct vm_pio_binding {
            const struct syle_uefi_pio *native;
            void *context;
            bool reset, ps2, pit2, rtc, passthrough, legacy_pic, default_pci_routes;
            uint32_t pci_address;
            const struct vm_pio_pci_route *pci_routes;
            size_t pci_route_count;
            size_t (*fetch)(void *, uint64_t, uint8_t *);
            bool (*scalar)(void *, uint64_t, uint64_t, const uint8_t *, size_t);
            bool tick_legacy;
            syle_legacy_irq_line irq_line;
            bool (*passthrough_port)(void *, unsigned);
            bool (*disk_port)(void *, unsigned);
            bool (*device)(void *, enum vm_pio_device, const struct vm_pio_request *);
    };

    /* Routes an already admitted exclusive CPU exit; device handlers own retirement.
     * Device callbacks receive transient request storage and must not retain it. */
    bool vm_pio_route(const struct cpu_instruction *, const struct cpu_instruction_io *, const struct vm_pio_binding *);
#ifdef __cplusplus
    }
#endif

#endif
