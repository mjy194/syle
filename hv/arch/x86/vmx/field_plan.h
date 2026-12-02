#ifndef SYLE_VMX_FIELD_PLAN_H
#define SYLE_VMX_FIELD_PLAN_H
#include <stdbool.h>
#include <stdint.h>
#define LVP_MAX_FIELDS 96u
struct lvp_caps {
 uint64_t pin,primary,secondary,entry,exit,ept;
 uint64_t cr0_fixed0,cr0_fixed1,cr4_fixed0,cr4_fixed1;
 unsigned physical_bits,timer_shift;
 bool want_wbinvd; /* Must be true; no executable downgrade profile. */
};
struct lvp_field {uint32_t encoding; uint64_t value;};
struct lvp_plan {
 struct lvp_field fields[LVP_MAX_FIELDS];
 unsigned count;
 uint64_t gpr[15]; /* vmx_guest_registers order; initial values supplied by loader */
};
#endif
