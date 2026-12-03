#ifndef SYLE_VM_VCPU_STATE_H
#define SYLE_VM_VCPU_STATE_H

#include "../../hv/arch_state.h"

#ifdef __cplusplus
    extern "C" {
#endif

    struct lvn_context;
    struct fbd_bank;
    struct vcpu_gp_event;
    struct vcpu_debug_pf;
    struct vcpu_event_commit;

    struct cpu_state_binding {
            struct lvn_context *native;
            struct fbd_bank *debug;
            struct vcpu_gp_event *gp;
            struct vcpu_debug_pf *debug_pf;
            struct vcpu_event_commit *event;
    };

    bool cpu_local_events_valid(const struct vcpu_gp_event *, const struct vcpu_debug_pf *,
                                const struct vcpu_event_commit *);
    bool syle_vcpu_bind_state(struct lvs_state *, const struct cpu_state_binding *);

#ifdef __cplusplus
    }
#endif

#endif /* SYLE_VM_VCPU_STATE_H */
