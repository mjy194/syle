#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
    extern "C" {
#endif

    enum vm_round_outcome {
        VM_ROUND_CONTINUE,
        VM_ROUND_YIELD,
        VM_ROUND_IDLE,
        VM_ROUND_POWER_OFF,
        VM_ROUND_RESET,
        VM_ROUND_FAILED
    };

    struct vm_run_ops {
            void *context;
            bool (*begin)(void *);
            enum vm_round_outcome (*round)(void *, uint64_t remaining, uint64_t *consumed);
            uint32_t completion_allowance;
    };

    struct vm_run_result {
            enum vm_round_outcome outcome;
            uint64_t consumed;
    };

    /* Synchronous execution on the management owner. round must join every CPU
     * and settle entry receipts before returning. Extra completion work is bounded
     * explicitly; no unfinished hardware transaction may escape a round. */
    bool syle_vm_bind_execution(const struct vm_run_ops *, uint64_t budget);
    bool syle_vm_run(void *context, struct vm_run_result *);
#ifdef __cplusplus
    }
#endif
