#ifndef SYLE_VM_VCPU_LAPIC_REGISTER_H
#define SYLE_VM_VCPU_LAPIC_REGISTER_H

#include <stdbool.h>
#include <stdint.h>
#include "guest_apic.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Apply an MMIO access to a vCPU's LAPIC register bank after sampling the timer. */
bool syle_lapic_register_mmio(struct guest_apic *apic, uint32_t off, bool write, uint32_t *value, uint64_t now,
                              struct guest_apic_effect *effect);

#ifdef __cplusplus
}
#endif
#endif /* SYLE_VM_VCPU_LAPIC_REGISTER_H */
