#ifndef SYLE_VM_AP_INSTRUCTION_ROUTE_H
#define SYLE_VM_AP_INSTRUCTION_ROUTE_H
#include "vcpu/instructions.h"
#ifdef __cplusplus
extern "C" {
#endif
struct firmware_ap_cpu;
struct ftsc_state;
bool syle_route_ap_instruction(struct firmware_ap_cpu *,bool handoff,bool nested_enabled,bool debug_pf,
                               bool windows_policy,bool runtime_smp,const struct ftsc_state *tsc,const char **step);
#ifdef __cplusplus
}
#endif
#endif
