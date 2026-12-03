#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "runtime_abi.h"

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

    enum { VM_RUN_MAX_STAGES = 8 };
    typedef enum vm_round_outcome (*vm_run_stage_fn)(void *, uint64_t remaining, uint64_t *consumed);

    struct vm_run_ops {
            void *context;
            bool (*begin)(void *);
            vm_run_stage_fn stages[VM_RUN_MAX_STAGES];
            uint32_t completion_allowance;
    };

    struct vm_run_result {
            enum vm_round_outcome outcome;
            uint64_t consumed;
    };

    struct vm_entry_ops {
            void *context;
            bool (*execute)(void *);
            bool (*settle)(void *);
    };

    /* Run coordinator only. execute joins its executors and restores Host state.
     * Success requires settling even if admission closes during execute.
     * A failed execute retains its receipts for explicit quarantine/recovery. */
    bool syle_vm_ctx_entry(struct syle_vm_handle, const struct vm_entry_ops *);

    typedef enum vm_round_outcome (*vm_run_slice_fn)(void *, uint32_t index);

    /* Coordinator-only bounded continuation inside an active run. Each slice joins
     * executors and settles receipts before returning CONTINUE, YIELD or FAILED.
     * Closing admission or any failure forbids the next slice. */
    bool syle_vm_ctx_repeat(struct syle_vm_handle, uint32_t limit, vm_run_slice_fn, void *context);

    struct vm_burst_ops {
            void *context;
            bool (*eligible)(void *);
            bool (*dispatch)(void *);
            bool (*enter)(void *);
    };

    /* Only inside an admitted VM run, after the caller's receipt preconditions.
     * Each enter restores host state before returning. Stop on any false result. */
    bool syle_vm_ctx_burst(struct syle_vm_handle, const struct vm_burst_ops *, uint32_t limit, uint64_t *observed,
                           uint64_t *consumed);

    /* Ordered, contiguous stages; at least one is required. Each stage joins its
     * executors and settles hardware receipts before returning. consumed is the
     * cumulative cycle cost and must never decrease. A non-CONTINUE outcome skips
     * later stages. Completion allowance bounds the entire cycle, not each stage.
     * The resident device collection and execution bindings remain retained for
     * begin and all stages; closing admission prevents starting the next stage. */
    bool syle_vm_bind_execution(const struct vm_run_ops *, uint64_t budget);
    bool syle_vm_run(void *context, struct vm_run_result *);
#ifdef __cplusplus
    }
#endif
