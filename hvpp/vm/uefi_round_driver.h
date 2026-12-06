#pragma once
#include "run.h"

#ifdef __cplusplus
extern "C" {
#endif

enum syle_uefi_peer_decision {
    SYLE_UEFI_PEER_SKIP, SYLE_UEFI_PEER_RUN, SYLE_UEFI_PEER_GROUP, SYLE_UEFI_PEER_ERROR
};

/* Capabilities of the existing borrowed execution banks, not callbacks. */
struct syle_uefi_round_caps {
    unsigned count, host_cpus;
    bool rotate, runtime_parallel, fixed_parallel, group_deferred;
    bool nested_first, nested_second, nested_last;
    bool runtime_smp, nested_suspended, immediate_power, poweroff, io_failed;
    bool native_irq_policy;
};

struct syle_uefi_peer_state {
    bool suspended, halted, halt_if, primary_suspended;
};
struct firmware_vm;
bool syle_uefi_round_bind(struct firmware_vm *, struct vm_run_ops *);
#ifdef __cplusplus
}
#endif
