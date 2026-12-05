#include "exception_handler.hpp"

namespace syle::vm_runtime {

    bool exception_pending(const vcpu_gp_event *gp, const vcpu_debug_pf *debug_pf) noexcept {
        if (debug_pf && debug_pf->pending)
            return true;
        return gp && gp->pending;
    }

    uint64_t exception_info(const vcpu_debug_pf *debug_pf) noexcept {
        if (debug_pf && debug_pf->pending)
            return UINT64_C(0x80000b0e);
        return UINT64_C(0x80000b0d);
    }

    bool exception_inject_gp(vcpu_gp_event &gp, bool pic_inflight, bool irq_window_armed, bool pic_window,
                             uint64_t flags, void *ctx, bool (*rd_fn)(void *, uint32_t, uint64_t *),
                             bool (*wr_fn)(void *, uint32_t, uint64_t)) noexcept {
        uint64_t event = 0;
        if (gp.busy) {
            gp.failed = true;
            return false;
        }
        if (gp.failed || gp.pending || pic_inflight || irq_window_armed || pic_window || !rd_fn ||
            !rd_fn(ctx, 0x4016u, &event) || event)
            return false;
        return vcpu_gp_stage(&gp, flags, ctx, wr_fn);
    }

    bool exception_entry(syle_exception_entry_state &st, void *ctx,
                         bool (*rd_fn)(void *, uint32_t, uint64_t *)) noexcept {
        if (!st.gp || !rd_fn)
            return false;
        if (st.debug_pf) {
            if (!vcpu_debug_pf_entry(st.debug_pf, ctx, rd_fn))
                return false;
            if (st.debug_pf->pending)
                return !st.gp->pending && !st.gp->failed && !st.gp->busy;
        }
        if (st.gp->failed || st.gp->busy)
            return false;
        if (!st.gp->pending)
            return true;
        uint64_t v = 0;
        if (!st.irq_identity_ok || st.pic_inflight || st.pic_event_active || st.pic_reserved_serial || st.pic_window ||
            st.irq_window_armed || !vcpu_gp_entry(st.gp, ctx, rd_fn) || !rd_fn(ctx, 0x4826u, &v) || v ||
            !rd_fn(ctx, 0x4824u, &v) || v)
            return false;
        return true;
    }

    bool exception_after(vcpu_gp_event &gp, vcpu_debug_pf *debug_pf, bool proven, uint32_t vector,
                         uint32_t interruption, void *ctx, bool (*wr_fn)(void *, uint32_t, uint64_t)) noexcept {
        if (debug_pf && debug_pf->pending)
            return vcpu_debug_pf_complete(debug_pf, proven, vector, ctx, wr_fn);
        return vcpu_gp_complete(&gp, proven, vector, interruption, ctx, wr_fn);
    }

}  // namespace syle::vm_runtime

extern "C" bool syle_exception_pending(const struct vcpu_gp_event *gp, const struct vcpu_debug_pf *debug_pf) {
    return syle::vm_runtime::exception_pending(gp, debug_pf);
}

extern "C" uint64_t syle_exception_info(const struct vcpu_debug_pf *debug_pf) {
    return syle::vm_runtime::exception_info(debug_pf);
}

extern "C" bool syle_exception_inject_gp(struct vcpu_gp_event *gp, bool pic_inflight, bool irq_window_armed,
                                         bool pic_window, uint64_t flags, void *ctx,
                                         bool (*rd_fn)(void *, uint32_t, uint64_t *),
                                         bool (*wr_fn)(void *, uint32_t, uint64_t)) {
    return gp ? syle::vm_runtime::exception_inject_gp(*gp, pic_inflight, irq_window_armed, pic_window, flags, ctx, rd_fn,
                                                wr_fn)
              : false;
}

extern "C" bool syle_exception_entry(struct syle_exception_entry_state *st, void *ctx,
                                     bool (*rd_fn)(void *, uint32_t, uint64_t *)) {
    return st ? syle::vm_runtime::exception_entry(*st, ctx, rd_fn) : false;
}

extern "C" bool syle_exception_after(struct vcpu_gp_event *gp, struct vcpu_debug_pf *debug_pf, bool proven,
                                     uint32_t vector, uint32_t interruption, void *ctx,
                                     bool (*wr_fn)(void *, uint32_t, uint64_t)) {
    return gp ? syle::vm_runtime::exception_after(*gp, debug_pf, proven, vector, interruption, ctx, wr_fn) : false;
}
