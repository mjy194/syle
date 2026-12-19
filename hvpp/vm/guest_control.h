#ifndef SYLE_GUEST_CONTROL_H
#define SYLE_GUEST_CONTROL_H
#include "../../include/syle/hv.h"
#include <stdbool.h>
#include <stdint.h>
#include "guest_control.h"
/* Single BSP, non-preemptible management entry. No SMP synchronization.
 * Backend initialization requires a fresh, unowned controller.
 * Every callback must restore a safe host context before returning, including
 * error returns. Unsafe host restoration must fail-stop, never return to user.
 * Quarantine tracks resource ownership, not permission to run with dirty host.
 * Lifecycle callbacks return zero on success. start can also report
 * SYLE_GUEST_POWERED_OFF once the guest and its device DMA are quiescent.
 * prepare owns ALL partial allocations until release succeeds, even on error.
 * start must return boundedly to management. Success means runnable, not Linux
 * boot success. stop must quiesce execution and restore host before returning.
 * release may free RAM only after VMCLEAR/INVEPT/VMXOFF as applicable succeeds.
 * Failed callbacks may retain ownership; controller never invents cleanup. */
struct guest_backend {
    int (*prepare)(void *context, uint64_t profile);
    int (*start)(void *context);
    int (*stop)(void *context);
    int (*release)(void *context);
    /* Optional bounded queues. send: 0 or negative ABI error; recv: byte or
     * negative ABI error (EBUSY for full/empty). Never host port passthrough. */
    int (*console_send)(void *context, uint8_t byte);
    int (*console_recv)(void *context);
    /* Pure RX capacity, 0..16 or negative ABI error. No queue/IRQ effects. */
    int (*console_space)(void *context);
};
struct guest_control {
    struct guest_backend backend;
    void *context;
    uint64_t manager, generation, handle;
    enum syle_guest_state state;
    bool busy, configured;
};
/* Legacy C storage is an adapter to vm's single policy implementation.
 * It remains caller-owned and must outlive callbacks and failed cleanup. */
#ifdef __cplusplus
extern "C" {
#endif
/* Register a bootstrap backend while its instance is empty, including late startup. */
bool hv_management_bind(const struct guest_backend *, void *context);

/* Validate CREATE operation handle/argument against active profile rules. */
bool guest_control_create_arg_valid(uint64_t handle, uint64_t argument);

/* Fresh, unowned object only. Never reinitialize a live/quarantined object. */
void guest_control_init(struct guest_control *, uint64_t manager,
                        const struct guest_backend *, void *context);
int64_t guest_control_call(struct guest_control *, uint64_t caller,
                          uint64_t operation, uint64_t handle, uint64_t argument);
/* Called on management exit/fault. Does not release unsafe resources; failures
 * retain quarantine. The caller must not reuse its owner identity afterward. */
int64_t guest_control_owner_exit(struct guest_control *, uint64_t caller);
#ifdef __cplusplus
}
#endif
#endif
