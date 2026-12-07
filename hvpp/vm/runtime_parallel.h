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
struct syle_rp_switch_ops {
    void *ctx;
    bool nested_enabled;
    uint64_t nested_page;
    unsigned nested_id;
    unsigned host_selected;
    unsigned selected_ap;
    unsigned cpu_count;
    uint64_t (*ap_page_at)(void *ctx, unsigned id);
    void (*clear_exit_cached)(void *ctx, unsigned id);
    bool (*switch_lane)(void *ctx, unsigned id, uint64_t from, uint64_t to, bool nested);
};
bool syle_rp_switch_vmcs(uint64_t from, uint64_t to, const struct syle_rp_switch_ops *ops);
#ifdef __cplusplus
}
#endif
#endif
