#ifndef SYLE_VM_RUNTIME_PARALLEL_H
#define SYLE_VM_RUNTIME_PARALLEL_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "../hv/arch_state.h"
enum { SYLE_RP_MAX_OWNERS = 128 };
struct firmware_ap_cpu;
struct firmware_vm;
void syle_rp_fixed_overlap(const struct lvn_context *, const struct firmware_ap_cpu *, unsigned count,
                           __uint128_t entered, bool nested);
bool syle_rp_release_vcpus(struct firmware_ap_cpu *, unsigned guest_vcpus);
bool syle_vm_run_ap_group(struct firmware_vm *, unsigned physical_count, unsigned guest_count,
                         bool trace_latency, enum lvs_result *bsp_outcome);
bool syle_rp_switch_vm(struct firmware_vm *vm, unsigned cpu_count, uint64_t from, uint64_t to);
void syle_rp_l1_group_run(struct firmware_vm *vm, unsigned cpu_count, __uint128_t mask,
                          enum lvs_result *bsp_result, enum lvs_result (*local_run)(unsigned));
#ifdef __cplusplus
}
#endif
#endif
