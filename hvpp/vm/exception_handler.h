#ifndef SYLE_VM_EXCEPTION_HANDLER_H
#define SYLE_VM_EXCEPTION_HANDLER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C++" {
extern "C" {
#endif

#include "vcpu/events.h"

struct syle_exception_entry_state {
    struct vcpu_gp_event *gp;
    struct vcpu_debug_pf *debug_pf; /* nullable when debug-PF disabled */
    bool irq_identity_ok;
    bool pic_inflight;
    bool pic_event_active;
    bool pic_reserved_serial;
    bool pic_window;
    bool irq_window_armed;
};

bool syle_exception_pending(const struct vcpu_gp_event *gp, const struct vcpu_debug_pf *debug_pf);
uint64_t syle_exception_info(const struct vcpu_debug_pf *debug_pf);
bool syle_exception_inject_gp(struct vcpu_gp_event *gp, bool pic_inflight, bool irq_window_armed, bool pic_window,
                              uint64_t flags, void *ctx, bool (*rd_fn)(void *, uint32_t, uint64_t *),
                              bool (*wr_fn)(void *, uint32_t, uint64_t));
bool syle_exception_entry(struct syle_exception_entry_state *st, void *ctx,
                          bool (*rd_fn)(void *, uint32_t, uint64_t *));
bool syle_exception_after(struct vcpu_gp_event *gp, struct vcpu_debug_pf *debug_pf, bool proven,
                          uint32_t vector, uint32_t interruption, void *ctx,
                          bool (*wr_fn)(void *, uint32_t, uint64_t));

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
namespace syle::vm_runtime {

    bool exception_pending(const vcpu_gp_event *gp, const vcpu_debug_pf *debug_pf) noexcept;
    uint64_t exception_info(const vcpu_debug_pf *debug_pf) noexcept;
    bool exception_inject_gp(vcpu_gp_event &gp, bool pic_inflight, bool irq_window_armed, bool pic_window,
                             uint64_t flags, void *ctx, bool (*rd_fn)(void *, uint32_t, uint64_t *),
                             bool (*wr_fn)(void *, uint32_t, uint64_t)) noexcept;
    bool exception_entry(syle_exception_entry_state &st, void *ctx,
                         bool (*rd_fn)(void *, uint32_t, uint64_t *)) noexcept;
    bool exception_after(vcpu_gp_event &gp, vcpu_debug_pf *debug_pf, bool proven, uint32_t vector,
                         uint32_t interruption, void *ctx, bool (*wr_fn)(void *, uint32_t, uint64_t)) noexcept;

}  // namespace syle::vm_runtime
}
#endif /* __cplusplus */

#endif /* SYLE_VM_EXCEPTION_HANDLER_H */
