#ifndef SYLE_HV_VMX_NESTED_PARALLEL_H
#define SYLE_HV_VMX_NESTED_PARALLEL_H

#include <stdbool.h>
#include <stdint.h>

#include "../../abi/arch_state.h"

#ifdef __cplusplus
extern "C++" {
    extern "C" {
#endif

#define SYLE_VMX_PARALLEL_MAX_HOSTS 16u

    /* Narrow callback table for running one VMCS02 per distinct physical owner in parallel. */
    struct vmx_nested_parallel_io {
            void *ctx;
            unsigned vcpu_count;
            unsigned host_cpu_count;
            unsigned local_vcpu_id;
            bool pair;

            bool (*peer_eligible)(void *ctx, unsigned vcpu_id);
            bool (*prepare_peer)(void *ctx, unsigned owner, unsigned vcpu_id, uint64_t *prev_page,
                                 unsigned *prev_resume);
            enum lvs_result (*run_bsp)(void *ctx, unsigned vcpu_id, bool *valid_exit);
            void (*fatal)(void);
            void (*account_overlap)(void *ctx, unsigned owner, unsigned vcpu_id, bool valid_exit,
                                    uint64_t *entry_tsc, uint64_t *exit_tsc, uint64_t *skew);
            void (*record_pair_overlap)(void *ctx, unsigned owner_a, unsigned vcpu_a, unsigned owner_b,
                                        unsigned vcpu_b, uint64_t total_skew);
            void (*record_all_overlap)(void *ctx);
            void (*restore_peer)(void *ctx, unsigned owner, unsigned vcpu_id, uint64_t prev_page,
                                 unsigned prev_resume, enum lvs_result outcome);
    };

    enum lvs_result vmx_nested_run_parallel_group(const struct vmx_nested_parallel_io *io);

    struct vmx_nested_fixed_group_io {
            void *ctx;
            unsigned owner;
            unsigned vcpu_count;
            unsigned host_cpu_count;
            bool pair;
            enum lvs_result (*run_solo)(void *ctx, unsigned owner);
            bool (*peer_eligible)(void *ctx, unsigned vcpu_id);
            bool (*prepare_peer)(void *ctx, unsigned vcpu_id, uint32_t *saved_resume);
            bool (*run_group)(void *ctx, const bool *run, unsigned count,
                              enum lvs_result *outcomes, bool *valid_exits);
            void (*record_overlap)(void *ctx, uint64_t entered_mask);
            bool (*restore_peer)(void *ctx, unsigned vcpu_id, uint32_t saved_resume,
                                 enum lvs_result outcome);
            void (*fatal)(void);
    };
    enum lvs_result vmx_nested_run_fixed_group(const struct vmx_nested_fixed_group_io *io);

#ifdef __cplusplus
    }
#endif

#ifdef __cplusplus
#include "../../host/host_mp.h"

namespace syle::vmx {

    [[nodiscard]] lvs_result run_parallel_l2_group(const vmx_nested_parallel_io &io, const syle_hmp_group_ops &group) noexcept;
    [[nodiscard]] lvs_result run_fixed_l2_group(const vmx_nested_fixed_group_io &io) noexcept;

}  // namespace syle::vmx
}
#endif /* __cplusplus */

#endif /* SYLE_HV_VMX_NESTED_PARALLEL_H */
