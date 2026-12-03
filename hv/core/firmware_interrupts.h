#ifndef SYLE_FIRMWARE_INTERRUPTS_H
#define SYLE_FIRMWARE_INTERRUPTS_H
#include <stdbool.h>
#include <stdint.h>
/* VM runtime handoff/policy and aggregate observation receipts. Device
 * registers live in devices.state->ioapic and per-vCPU LAPIC/TPR state; active marks
 * the runtime interrupt path handoff, not HV enable or VMCS ownership. */
struct firmware_interrupt_runtime {
 uint64_t staged,accepted,eois;
 bool active,native_pause;
};
#endif
