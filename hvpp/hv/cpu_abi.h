#ifndef SYLE_HV_CPU_ABI_H
#define SYLE_HV_CPU_ABI_H
#include "../vm/vcpu/state.h"

#ifdef __cplusplus
    extern "C" {
#endif

    struct hv_msr_slot {
            uint32_t msr, reserved;
            uint64_t value;
    };

    struct hv_msr_lists {
            struct hv_msr_slot guest[LVS_MSR_COUNT], host[LVS_MSR_COUNT];
    };
    /* Internal language boundary; the lvs_* declarations live in vm/vcpu/state.h. */
    enum lvs_result syle_hvcpu_run_list(struct lvs_state *, const struct lvs_ops *, struct hv_msr_lists *,
                                        uint64_t *cached_slice, uint64_t slice);
    bool syle_hvcpu_init(struct lvs_state *);
    enum lvs_result syle_hvcpu_run(struct lvs_state *, const struct lvs_ops *);
    bool syle_hvcpu_restore_host(struct lvs_state *, const struct lvs_ops *);
    enum lvs_result syle_hvcpu_run_raw(struct lvs_state *, const struct lvs_ops *);
    enum lvs_result syle_vcpu_run_with(struct lvs_state *, const struct lvs_ops *, void *,
                                       enum lvs_result (*)(void *, struct lvs_state *, const struct lvs_ops *));
    bool syle_vm_bind_cpu(unsigned, struct lvs_state *);
    bool syle_vm_close_cpu(unsigned, struct lvs_state *);
#ifdef __cplusplus
    }
#endif

#endif
