#ifndef SYLE_HV_HOST_PARALLEL_H
#define SYLE_HV_HOST_PARALLEL_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C++" {
extern "C" {
#endif
#include "../abi/arch_state.h"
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
bool syle_hp_close_ap(bool bound, bool cpu_active, bool *vmxe_changed, uint64_t saved_cr4, unsigned *entry_write_count, const struct syle_hp_close_ops *ops);
bool syle_hp_shared_invept(unsigned ap_count, bool bsp_active, uint64_t eptp, const struct syle_hp_invept_ops *ops);
uint64_t syle_hp_overlap_ticks(uint64_t local_entry, uint64_t local_exit, uint64_t remote_entry, uint64_t remote_exit, uint64_t uncertainty);
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
namespace syle::hv_runtime {
bool hp_close_ap(bool bound, bool cpu_active, bool &vmxe_changed, uint64_t saved_cr4, unsigned *entry_write_count, const syle_hp_close_ops &ops) noexcept;
bool hp_shared_invept(unsigned ap_count, bool bsp_active, uint64_t eptp, const syle_hp_invept_ops &ops) noexcept;
uint64_t hp_overlap_ticks(uint64_t e0, uint64_t x0, uint64_t e1, uint64_t x1, uint64_t unc) noexcept;
}
}
#endif /* __cplusplus */

#endif
