#include "guest_control.h"

/* Stable C ABI for C backends and existing callers. Lifecycle policy lives
 * only in core/vm.cpp; these adapters introduce no additional state. */
extern "C" void syle_vm_initialize(struct guest_control *, uint64_t,
                              const struct guest_backend *, void *);
extern "C" int64_t syle_vm_call(struct guest_control *, uint64_t, uint64_t, uint64_t, uint64_t);
extern "C" int64_t syle_vm_owner_exit(struct guest_control *, uint64_t);

void guest_control_init(struct guest_control *state, uint64_t manager,
                        const struct guest_backend *backend, void *context) {
    syle_vm_initialize(state, manager, backend, context);
}

int64_t guest_control_call(struct guest_control *state, uint64_t caller,
                          uint64_t operation, uint64_t handle, uint64_t argument) {
    return syle_vm_call(state, caller, operation, handle, argument);
}

int64_t guest_control_owner_exit(struct guest_control *state, uint64_t caller) {
    return syle_vm_owner_exit(state, caller);
}
