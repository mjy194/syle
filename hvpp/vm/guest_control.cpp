#include "guest_control.h"

#include <limits.h>

#include "../support/busy_scope.hpp"

namespace syle::detail {

    namespace {

        void vm_init_raw(guest_control &state, uint64_t manager, const guest_backend *backend, void *context) noexcept {
            state = {};
            state.manager = manager;
            state.context = context;
            if (backend && backend->prepare && backend->start && backend->stop && backend->release && manager) {
                state.backend = *backend;
                state.configured = true;
            }
        }

        int64_t vm_dispose_raw(guest_control &state) noexcept {
            if (state.state == SYLE_GUEST_RUNNING || state.state == SYLE_GUEST_QUARANTINED) {
                if (state.backend.stop(state.context)) {
                    state.state = SYLE_GUEST_QUARANTINED;
                    return -SYLE_GUEST_EQUARANTINED;
                }
                state.state = SYLE_GUEST_STOPPED;
            }
            if (state.backend.release(state.context)) {
                state.state = SYLE_GUEST_QUARANTINED;
                return -SYLE_GUEST_EQUARANTINED;
            }
            state.state = SYLE_GUEST_EMPTY;
            state.handle = 0;
            return 0;
        }

        int64_t vm_call_locked_raw(guest_control &state, uint64_t operation, uint64_t handle,
                                   uint64_t argument) noexcept {
            if (operation < SYLE_GUEST_CREATE || operation > SYLE_GUEST_CONSOLE_SPACE)
                return -SYLE_GUEST_EINVAL;
            if (operation == SYLE_GUEST_CREATE) {
                if (!guest_control_create_arg_valid(handle, argument))
                    return -SYLE_GUEST_EINVAL;
                if (!state.configured)
                    return -SYLE_GUEST_ENOTSUP;
                if (state.state != SYLE_GUEST_EMPTY)
                    return -SYLE_GUEST_EBUSY;
                if (state.generation == INT64_MAX)
                    return -SYLE_GUEST_EEXHAUSTED;
                state.handle = ++state.generation;
                state.state = SYLE_GUEST_READY;
                if (state.backend.prepare(state.context, argument)) {
                    state.state = SYLE_GUEST_QUARANTINED;
                    if (vm_dispose_raw(state))
                        return -SYLE_GUEST_EQUARANTINED;
                    return -SYLE_GUEST_EBACKEND;
                }
                return static_cast<int64_t>(state.handle);
            }
            if (operation == SYLE_GUEST_CONSOLE_SEND ? argument > 255 : argument != 0)
                return -SYLE_GUEST_EINVAL;
            if (!state.configured)
                return -SYLE_GUEST_ENOTSUP;
            if (operation == SYLE_GUEST_REAP) {
                if (handle)
                    return -SYLE_GUEST_EINVAL;
                return state.state == SYLE_GUEST_EMPTY ? 0 : vm_dispose_raw(state);
            }
            if (!handle || handle != state.handle || state.state == SYLE_GUEST_EMPTY)
                return -SYLE_GUEST_ENOENT;
            if (operation == SYLE_GUEST_STATUS)
                return state.state;
            if (operation == SYLE_GUEST_DESTROY)
                return vm_dispose_raw(state);
            if (state.state == SYLE_GUEST_QUARANTINED)
                return -SYLE_GUEST_EQUARANTINED;
            if (operation == SYLE_GUEST_CONSOLE_SPACE) {
                if (state.state != SYLE_GUEST_RUNNING)
                    return -SYLE_GUEST_ESTATE;
                if (!state.backend.console_space)
                    return -SYLE_GUEST_ENOTSUP;
                int available = state.backend.console_space(state.context);
                return available > 16 ? -SYLE_GUEST_EBACKEND : available;
            }
            if (operation == SYLE_GUEST_CONSOLE_SEND)
                return state.backend.console_send
                           ? state.backend.console_send(state.context, static_cast<uint8_t>(argument))
                           : -SYLE_GUEST_ENOTSUP;
            if (operation == SYLE_GUEST_CONSOLE_RECV)
                return state.backend.console_recv ? state.backend.console_recv(state.context) : -SYLE_GUEST_ENOTSUP;
            if (operation == SYLE_GUEST_START || operation == SYLE_GUEST_STEP) {
                if (operation == SYLE_GUEST_STEP
                        ? state.state != SYLE_GUEST_RUNNING
                        : (state.state != SYLE_GUEST_READY && state.state != SYLE_GUEST_STOPPED &&
                           state.state != SYLE_GUEST_POWERED_OFF))
                    return -SYLE_GUEST_ESTATE;
                int result = state.backend.start(state.context);
                if (result == SYLE_GUEST_POWERED_OFF) {
                    state.state = SYLE_GUEST_POWERED_OFF;
                    return result;
                }
                if (result) {
                    state.state = SYLE_GUEST_QUARANTINED;
                    return -SYLE_GUEST_EBACKEND;
                }
                state.state = SYLE_GUEST_RUNNING;
                return 0;
            }
            if (state.state == SYLE_GUEST_STOPPED)
                return 0;
            if (state.state != SYLE_GUEST_RUNNING)
                return -SYLE_GUEST_ESTATE;
            if (state.backend.stop(state.context)) {
                state.state = SYLE_GUEST_QUARANTINED;
                return -SYLE_GUEST_EQUARANTINED;
            }
            state.state = SYLE_GUEST_STOPPED;
            return 0;
        }

        int64_t vm_call_raw(guest_control &state, uint64_t caller, uint64_t operation, uint64_t handle,
                            uint64_t argument) noexcept {
            if (!caller || caller != state.manager)
                return -SYLE_GUEST_EPERM;
            if (state.busy)
                return -SYLE_GUEST_EBUSY;
            busy_scope busy(state.busy);
            return vm_call_locked_raw(state, operation, handle, argument);
        }

        int64_t vm_owner_exit_raw(guest_control &state, uint64_t caller) noexcept {
            if (!caller || caller != state.manager)
                return -SYLE_GUEST_EPERM;
            if (state.busy)
                return -SYLE_GUEST_EBUSY;
            int64_t result;
            {
                busy_scope busy(state.busy);
                result = state.state == SYLE_GUEST_EMPTY ? 0 : vm_dispose_raw(state);
            }
            if (!result)
                state.manager = 0;
            return result;
        }

    }  // namespace

}  // namespace syle::detail

extern "C" bool guest_control_create_arg_valid(uint64_t handle, uint64_t argument) {
    uint64_t profile = argument;
#ifdef SYLE_RUNTIME_SMP
    if ((argument >> SYLE_GUEST_CREATE_VCPU_SHIFT) > SYLE_GUEST_MAX_VCPUS)
        return false;
    profile = argument & SYLE_GUEST_CREATE_PROFILE_MASK;
#endif
    bool valid_profile = profile == SYLE_GUEST_BOOT_PROFILE;
#ifdef SYLE_NESTED_VMX
    valid_profile |= profile == SYLE_GUEST_NESTED_BOOT_PROFILE;
#endif
    return !handle && valid_profile;
}

extern "C" void guest_control_init(struct guest_control *state, uint64_t manager,
                                   const struct guest_backend *backend, void *context) {
    if (state)
        syle::detail::vm_init_raw(*state, manager, backend, context);
}

extern "C" int64_t guest_control_call(struct guest_control *state, uint64_t caller,
                                      uint64_t operation, uint64_t handle, uint64_t argument) {
    return state ? syle::detail::vm_call_raw(*state, caller, operation, handle, argument) : -SYLE_GUEST_EINVAL;
}

extern "C" int64_t guest_control_owner_exit(struct guest_control *state, uint64_t caller) {
    return state ? syle::detail::vm_owner_exit_raw(*state, caller) : -SYLE_GUEST_EINVAL;
}
