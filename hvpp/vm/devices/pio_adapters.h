#ifndef SYLE_VM_DEVICES_PIO_ADAPTERS_H
#define SYLE_VM_DEVICES_PIO_ADAPTERS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
    extern "C" {
#endif

    #include "../../../hv/devices/pic/masked.h"
    #include "../../../hv/devices/pit/channel2.h"
    #include "../../../hv/devices/uart/model.h"
    #include "../../../hv/devices/uart/runtime.h"
    #include "../../../hv/platform/legacy_isa.h"

    /* Legacy ISA (PIC/PIT0/COM1) byte PIO retirement adapters. */
    bool lpd_ports(struct lpd_domain *, uint64_t[15], uint64_t, uint64_t, unsigned, uint64_t, void *,
                   bool (*)(void *, uint32_t, uint64_t));
    bool lpd_pit_io(struct lpd_domain *, uint64_t[15], uint64_t, uint64_t, unsigned, uint64_t, void *,
                    bool (*)(void *, uint32_t, uint64_t));
    bool lpd_uart_io(struct lpd_domain *, uint64_t[15], uint64_t, uint64_t, unsigned, void *,
                     bool (*)(void *, uint32_t, uint64_t));

    /* Restricted masked PIC byte PIO retirement adapters. */
    bool lpic_io_flags(struct lpic_state *, uint64_t gpr[15], uint64_t rip, unsigned cpl, uint64_t reason,
                       uint64_t qualification, unsigned length, uint64_t rflags, void *,
                       bool (*write)(void *, uint32_t, uint64_t));
    bool lpic_io(struct lpic_state *, uint64_t gpr[15], uint64_t rip, unsigned cpl, uint64_t reason,
                 uint64_t qualification, unsigned len, void *, bool (*write)(void *, uint32_t, uint64_t));

    /* PIT channel 2 byte PIO and synthetic RDTSC retirement adapters. */
    enum lpit_result { LPIT_REJECTED = -1, LPIT_FATAL = -2, LPIT_COMMITTED = 0 };
    enum lpit_result lpit2_io(struct lpit2 *, uint64_t[15], uint64_t rip, unsigned cpl, uint32_t reason,
                              uint64_t qualification, unsigned length, uint64_t tick, void *,
                              bool (*)(void *, uint32_t, uint64_t));
    enum lpit_result lpit2_rdtsc(struct lpit2 *, uint64_t[15], uint64_t rip, unsigned cpl, uint32_t reason,
                                 unsigned length, uint64_t tick, void *, bool (*)(void *, uint32_t, uint64_t));

    /* UART model and standalone UART runtime byte PIO retirement adapters. */
    bool lumio_apply(struct linux_uart *, uint64_t gpr[15], uint64_t rip, unsigned cpl, uint64_t reason,
                     uint64_t qualification, unsigned len, void *, bool (*write)(void *, uint32_t, uint64_t),
                     bool *irq_level);
    enum lurt_result lurt_guest_io(struct linux_uart_runtime *, uint64_t gpr[15], uint64_t rip, unsigned cpl,
                                   uint64_t reason, uint64_t qualification, unsigned len, void *,
                                   bool (*vmwrite)(void *, uint32_t, uint64_t));

#ifdef __cplusplus
    }
#endif

#endif /* SYLE_VM_DEVICES_PIO_ADAPTERS_H */
