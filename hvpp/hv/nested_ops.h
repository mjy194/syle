#ifndef SYLE_HV_NESTED_OPS_H
#define SYLE_HV_NESTED_OPS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
    extern "C" {
#endif

    /* Narrow vendor-neutral nested virtualization contract exposed to VM coordination.
     * Concrete implementations live strictly inside hv/vmx/nested/ or hv/svm/nested/. */
    enum syle_nested_status {
        SYLE_NESTED_NOT_HANDLED = 0,
        SYLE_NESTED_CONTINUE,
        SYLE_NESTED_YIELD,
        SYLE_NESTED_FAULT
    };

    struct syle_nested_ops {
            void *ctx;
            bool (*is_msr_supported)(void *ctx, uint32_t msr);
            enum syle_nested_status (*handle_insn)(void *ctx, uint32_t cpu_id, uint32_t reason, uint64_t rip,
                                                   uint32_t insn_len, uint64_t qualification, uint64_t rflags);
            enum syle_nested_status (*handle_msr)(void *ctx, uint32_t cpu_id, uint32_t msr, bool write,
                                                  uint64_t *value);
            enum syle_nested_status (*enter_l2_slice)(void *ctx, uint32_t cpu_id, uint64_t budget, uint64_t *consumed);
            bool (*quiesce)(void *ctx);
            bool (*release)(void *ctx);
    };

#ifdef __cplusplus
    }
#endif
#endif /* SYLE_HV_NESTED_OPS_H */
