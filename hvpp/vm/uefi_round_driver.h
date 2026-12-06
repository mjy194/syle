#pragma once
#include "run.h"

#ifdef __cplusplus
extern "C" {
#endif

enum syle_uefi_peer_decision {
    SYLE_UEFI_PEER_SKIP, SYLE_UEFI_PEER_RUN, SYLE_UEFI_PEER_GROUP, SYLE_UEFI_PEER_ERROR
};

struct syle_uefi_peer_plan {
    unsigned count, host_cpus;
    bool rotate, post_handoff, runtime_parallel, nested_l1_launched;
    bool nested_second_launched, nested_last_launched;
    unsigned *cursor, *nested_turn;
    void (*select)(void *, unsigned);
    enum syle_uefi_peer_decision (*probe)(void *, unsigned);
    bool (*step)(void *);
    void (*publish)(void *, bool, bool, uint64_t, uint64_t);
};

struct syle_uefi_peer_completion {
    unsigned count, host_cpus;
    bool runtime_parallel, scheduled, after_receipt;
    bool *local_turn;
    uint64_t candidates[2];
    void (*select)(void *, unsigned);
    bool (*runnable)(void *, unsigned);
    bool (*step)(void *);
    bool (*group)(void *, uint64_t low, uint64_t high);
    bool (*run_runtime_group)(void *);
};

enum syle_uefi_primary_route {
    SYLE_UEFI_PRIMARY_NATIVE, SYLE_UEFI_PRIMARY_PARKED, SYLE_UEFI_PRIMARY_NESTED
};

/* Borrowed for the lifetime of the execution binding, on the VM owner. */
struct firmware_smp_state;
struct syle_peer_completion_ops {
    unsigned host_cpus,count;
    bool (*run_runtime_group)(void *);
    void (*select)(void *,unsigned);
    bool (*runnable)(void *,unsigned);
    bool (*step)(void *);
    bool (*group)(void *,uint64_t,uint64_t);
};
void syle_plan_peer_completion(struct firmware_smp_state *,struct syle_uefi_peer_completion *,
                               const struct syle_peer_completion_ops *);

struct syle_uefi_round_io {
    void *ctx;
    bool (*begin)(void *);
    void (*clear_pending_exit)(void *);
    bool (*service_devices)(void *);
    enum vm_round_outcome (*before_entry)(void *);
    void (*peer_plan)(void *, struct syle_uefi_peer_plan *);
    enum syle_uefi_primary_route (*primary_route)(void *);
    bool (*service_parked)(void *);
    bool (*resume_nested)(void *);
    vm_run_stage_fn enter_native;
    bool (*clock_burst)(void *, struct syle_vm_handle *, struct vm_burst_ops *, uint64_t **);
    bool (*has_pending_exit)(void *);
    void (*peer_completion)(void *, struct syle_uefi_peer_completion *);
    bool (*dispatch_exit)(void *, uint64_t);
    uint64_t (*exit_reason)(void *);
    void (*retire_exit)(void *);
    enum vm_round_outcome (*after_exit)(void *);
    void (*failure)(void *, unsigned);
};

bool syle_uefi_round_build(struct syle_uefi_round_io *, struct vm_run_ops *);

#ifdef __cplusplus
}
#endif
