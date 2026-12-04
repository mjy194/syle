#ifndef SYLE_HV_VMX_NESTED_PARALLEL_H
#define SYLE_HV_VMX_NESTED_PARALLEL_H

#include <stdbool.h>
#include <stdint.h>

#include "../../arch_state.h"

#ifdef __cplusplus
    extern "C" {
#endif

#define SYLE_VMX_PARALLEL_MAX_HOSTS 16u

    /* Narrow callback table for running one VMCS02 per distinct physical owner in parallel. */
    struct vmx_nested_parallel_io {
            void *ctx;
            unsigned vcpu_count;
            unsigned host_cpu_count;
            unsigned local_vcpu_id;
            unsigned local_owner;
            bool pair;

            unsigned (*owner_of)(void *ctx, unsigned vcpu_id);
            bool (*peer_eligible)(void *ctx, unsigned vcpu_id);
            bool (*prepare_peer)(void *ctx, unsigned owner, unsigned vcpu_id, uint64_t *prev_page,
                                 unsigned *prev_resume);
            void (*submit_ap)(void *ctx, unsigned owner, unsigned vcpu_id);
            enum lvs_result (*run_bsp)(void *ctx, unsigned vcpu_id, bool *valid_exit);
            enum lvs_result (*wait_ap)(void *ctx, unsigned owner, bool *valid_exit);
            void (*account_overlap)(void *ctx, unsigned owner, unsigned vcpu_id, bool valid_exit,
                                    uint64_t *entry_tsc, uint64_t *exit_tsc, uint64_t *skew);
            void (*record_pair_overlap)(void *ctx, unsigned owner_a, unsigned vcpu_a, unsigned owner_b,
                                        unsigned vcpu_b, uint64_t total_skew);
            void (*record_all_overlap)(void *ctx);
            void (*restore_peer)(void *ctx, unsigned owner, unsigned vcpu_id, uint64_t prev_page,
                                 unsigned prev_resume, enum lvs_result outcome);
    };

    enum lvs_result vmx_nested_run_parallel_group(const struct vmx_nested_parallel_io *io);

#ifdef __cplusplus
    }
#endif
#endif /* SYLE_HV_VMX_NESTED_PARALLEL_H */
