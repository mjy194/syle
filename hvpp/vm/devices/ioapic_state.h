#ifndef SYLE_HV_IOAPIC_STATE_H
#define SYLE_HV_IOAPIC_STATE_H
#include "../../../hv/ioapic.h"

/* VM-wide I/O interrupt controller plus routing fields used by the current
 * multi-vCPU adapter. Keep stable while io.context is bound; accesses and
 * delivery callbacks are serialized with vCPU execution stopped. */
struct routed_ioapic_state {
        struct ioapic io;
        uint8_t id, destination[IOAPIC_PINS];
        uint16_t delivery[IOAPIC_PINS];
};
#endif
