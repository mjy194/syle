#ifndef SYLE_HV_HOST_PARALLEL_HPP
#define SYLE_HV_HOST_PARALLEL_HPP
#include "host_parallel.h"
namespace syle::hv_runtime {
bool hp_close_ap(bool bound, bool cpu_active, bool &vmxe_changed, uint64_t saved_cr4, unsigned *entry_write_count, const syle_hp_close_ops &ops) noexcept;
bool hp_shared_invept(unsigned ap_count, bool bsp_active, uint64_t eptp, const syle_hp_invept_ops &ops) noexcept;
uint64_t hp_overlap_ticks(uint64_t e0, uint64_t x0, uint64_t e1, uint64_t x1, uint64_t unc) noexcept;
void hp_count_overlap(uint64_t bsp_e, uint64_t bsp_x, unsigned ncpu, bool all_matched, bool nested, const syle_hp_overlap_ops &ops) noexcept;
void hp_calibrate_tsc(uint64_t &unc, void *ctx, uint64_t (*rd)(void *), bool (*rem)(void *, uint64_t *), void (*fatal)(void *)) noexcept;
void hp_report(unsigned ap_count, const syle_hp_report_ops &ops) noexcept;
bool hp_quiescent(unsigned sel, uint32_t bsp_id, uint32_t cur_id, unsigned ap_count, void *ctx, bool (*ap_q)(void *, unsigned)) noexcept;
bool hp_wait(uint64_t spins, void *ctx, bool (*idle)(void *), bool (*faulted)(void *), bool (*get_ok)(void *), void (*on_to)(void *), void (*fatal)(void *), void (*pause_fn)(void *)) noexcept;
}
#endif
