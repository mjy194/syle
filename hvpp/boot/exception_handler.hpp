#ifndef SYLE_BOOT_EXCEPTION_HANDLER_HPP
#define SYLE_BOOT_EXCEPTION_HANDLER_HPP

#include "exception_handler.h"

namespace syle::boot {

    bool exception_pending(const vcpu_gp_event *gp, const vcpu_debug_pf *debug_pf) noexcept;
    uint64_t exception_info(const vcpu_debug_pf *debug_pf) noexcept;
    bool exception_inject_gp(vcpu_gp_event &gp, bool pic_inflight, bool irq_window_armed, bool pic_window,
                             uint64_t flags, void *ctx, bool (*rd_fn)(void *, uint32_t, uint64_t *),
                             bool (*wr_fn)(void *, uint32_t, uint64_t)) noexcept;
    bool exception_entry(syle_exception_entry_state &st, void *ctx,
                         bool (*rd_fn)(void *, uint32_t, uint64_t *)) noexcept;
    bool exception_after(vcpu_gp_event &gp, vcpu_debug_pf *debug_pf, bool proven, uint32_t vector,
                         uint32_t interruption, void *ctx, bool (*wr_fn)(void *, uint32_t, uint64_t)) noexcept;

}  // namespace syle::boot

#endif /* SYLE_BOOT_EXCEPTION_HANDLER_HPP */
