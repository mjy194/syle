#ifndef SYLE_BOOT_RUNTIME_PARALLEL_H
#define SYLE_BOOT_RUNTIME_PARALLEL_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "../hv/arch_state.h"
enum { SYLE_RP_MAX_OWNERS = 128 };
struct syle_rp_lane_info { uint64_t cpu_page, vmcs_page, tr_base, idt_base; };
struct syle_rp_lane_ops {
 void *ctx; unsigned host_cpus, guest_vcpus; struct syle_rp_lane_info bsp_info;
 /* The host owns lane resources; a failed open leaves cleanup to the caller. */
 bool (*open_lane)(void *, unsigned, uint64_t *, struct syle_rp_lane_info *);
 void (*calibrate_tsc)(void *, unsigned);
 void (*log_text)(void *, const char *);
 void (*log_hex)(void *, uint64_t);
 void (*fatal)(void *);
};
struct syle_rp_release_ops {
 void *ctx; unsigned guest_vcpus;
 bool (*release_vcpu)(void *, unsigned, bool *, unsigned *, uint64_t *);
 void (*log_text)(void *, const char *);
 void (*log_hex)(void *, uint64_t);
};
struct syle_rp_tsc_span { bool valid; uint64_t entry_tsc, exit_tsc, uncertainty; };
struct syle_rp_group_ops {
 void *ctx; unsigned host_cpus, guest_vcpus; unsigned *host_cursors;
 bool (*clock_sync)(void *);
 uint64_t (*reference_now)(void *);
 bool (*check_candidate)(void *, unsigned, bool *);
 bool (*step_nested_suspended)(void *, unsigned, bool *);
 void (*latency_slot)(void *, unsigned, bool, bool, uint64_t);
 bool (*sample_tsc)(void *, uint64_t *);
 bool (*is_runnable)(void *, unsigned);
 bool (*prepare_ap)(void *, unsigned, unsigned, unsigned *);
 /* Once submitted, every remote owner must be joined before returning. */
 void (*submit_remote)(void *, unsigned, unsigned, unsigned);
 enum lvs_result (*run_bsp)(void *);
 bool (*run_local_ap)(void *, unsigned, enum lvs_result *);
 enum lvs_result (*wait_remote)(void *, unsigned);
 bool (*host_safe)(void *);
 void (*fatal)(void *);
 bool (*collect_ap_exit)(void *, unsigned, enum lvs_result, unsigned);
 void (*get_tsc_span)(void *, unsigned, unsigned, bool, struct syle_rp_tsc_span *);
 void (*record_pair_overlap)(void *, unsigned);
 void (*record_all_overlap)(void *);
 bool (*dispatch_ap_burst)(void *, unsigned);
 void (*reset_selected_ap)(void *);
 bool (*should_drop_ap)(void *, unsigned);
};
bool syle_rp_open_lanes(const struct syle_rp_lane_ops *ops);
bool syle_rp_release_vcpus(const struct syle_rp_release_ops *ops);
bool syle_rp_runtime_group(const struct syle_rp_group_ops *ops, enum lvs_result *bsp_outcome);
#ifdef __cplusplus
}
#endif
#endif
