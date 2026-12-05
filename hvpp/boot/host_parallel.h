#ifndef SYLE_BOOT_HOST_PARALLEL_H
#define SYLE_BOOT_HOST_PARALLEL_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "../hv/arch_state.h"
struct syle_hp_close_ops {
 void *ctx;
 bool (*is_owner)(void *);
 bool (*release_primary)(void *);
 bool (*close_host)(void *);
 uint64_t (*restore_cr4)(void *, uint64_t);
 bool (*reset_closed)(void *);
};
struct syle_hp_invept_ops {
 void *ctx;
 bool (*ap_idle)(void *, unsigned);
 bool (*ap_active)(void *, unsigned);
 bool (*bsp_invept)(void *, uint64_t);
 void (*submit_shootdown)(void *, unsigned, uint64_t);
 bool (*wait_ap)(void *, unsigned);
 void (*on_shootdown_ack)(void *, unsigned);
};
struct syle_hp_report_row {
 uint64_t entries, l1_pairs, nested_pairs, overlap_ticks, tsc_uncertainty, cross_ipis, shootdowns, host_ipis,
  bsp_flushes, nested_flushes, all_l1_overlaps, all_nested_overlaps, ap_vmx_active, ap_vmxon, ap_vmcs;
};
struct syle_hp_report_ops {
 void *ctx;
 void (*read_and_reset_ap)(void *, unsigned, struct syle_hp_report_row *);
 void (*reset_pool_totals)(void *);
 void (*log_text)(void *, const char *);
 void (*log_hex)(void *, uint64_t);
};
struct syle_hp_overlap_ops {
 void *ctx;
 bool (*ap_in_mask)(void *, unsigned);
 void (*get_ap_span)(void *, unsigned, uint64_t *, uint64_t *, uint64_t *);
 void (*record_pair)(void *, unsigned, uint64_t, bool);
 void (*record_all)(void *, bool);
};
bool syle_hp_close_ap(bool bound, bool cpu_active, bool *vmxe_changed, uint64_t saved_cr4, unsigned *entry_write_count, const struct syle_hp_close_ops *ops);
bool syle_hp_shared_invept(unsigned ap_count, bool bsp_active, uint64_t eptp, const struct syle_hp_invept_ops *ops);
uint64_t syle_hp_overlap_ticks(uint64_t local_entry, uint64_t local_exit, uint64_t remote_entry, uint64_t remote_exit, uint64_t uncertainty);
void syle_hp_count_overlap(uint64_t bsp_entry, uint64_t bsp_exit, unsigned guest_vcpus, bool all_mask_matched, bool nested, const struct syle_hp_overlap_ops *ops);
void syle_hp_calibrate_tsc(uint64_t *uncertainty_out, void *ctx, uint64_t (*read_tsc)(void *), bool (*remote_tsc)(void *, uint64_t *), void (*fatal)(void *));
void syle_hp_report(unsigned ap_count, const struct syle_hp_report_ops *ops);
bool syle_hp_quiescent(unsigned selected, uint32_t bsp_id, uint32_t current_lapic_id, unsigned ap_count, void *ctx, bool (*ap_quiescent)(void *, unsigned));
bool syle_hp_wait(uint64_t max_spins, void *ctx, bool (*is_idle)(void *), bool (*is_faulted)(void *), bool (*get_ok)(void *), void (*on_timeout)(void *), void (*fatal)(void *), void (*pause_fn)(void *));
#ifdef __cplusplus
}
#endif
#endif
