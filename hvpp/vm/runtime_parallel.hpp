#ifndef SYLE_VM_RUNTIME_PARALLEL_HPP
#define SYLE_VM_RUNTIME_PARALLEL_HPP
#include "runtime_parallel.h"
namespace syle::vm_runtime {
// Called only after all submitted lanes are joined and the exits collected.
void record_runtime_overlap(const lvn_context &bsp, const firmware_ap_cpu *aps, unsigned count,
                            const unsigned *ids, bool bsp_exited) noexcept;
bool run_ap_group(firmware_vm &, unsigned physical_count, unsigned guest_count, bool trace_latency,
                  lvs_result *bsp_outcome) noexcept;
bool switch_vmcs(firmware_vm &vm, unsigned cpu_count, uint64_t from, uint64_t to) noexcept;
void l1_group_run(firmware_vm &vm, unsigned cpu_count, __uint128_t mask, lvs_result *bsp_result,
                  lvs_result (*local_run)(unsigned)) noexcept;
}
#endif
