#include "vm.hpp"
#include "../support/busy_scope.hpp"
#include <limits.h>

namespace syle {

vm::~vm() noexcept {
    if (_state.busy || _state.state != SYLE_GUEST_EMPTY) __builtin_trap();
}

void vm::initialize(uint64_t manager, const guest_backend* backend, void* context) noexcept {
    initialize_legacy(_state, manager, backend, context);
}

void vm::initialize_legacy(guest_control& state, uint64_t manager,
                            const guest_backend* backend, void* context) noexcept {
    state = {};
    state.manager = manager;
    state.context = context;
    if (backend && backend->prepare && backend->start && backend->stop &&
        backend->release && manager) {
        state.backend = *backend;
        state.configured = true;
    }
}

int64_t vm::dispose(guest_control& state) noexcept {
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

int64_t vm::call_locked(guest_control& state, uint64_t operation,
                        uint64_t handle, uint64_t argument, vm* logical) noexcept {
    if (operation < SYLE_GUEST_CREATE || operation > SYLE_GUEST_CONSOLE_SPACE)
        return -SYLE_GUEST_EINVAL;
    if (operation == SYLE_GUEST_CREATE) {
        uint64_t profile = argument;
#ifdef SYLE_M2_RUNTIME_SMP
        if ((argument >> SYLE_GUEST_CREATE_VCPU_SHIFT) > SYLE_GUEST_MAX_VCPUS)
            return -SYLE_GUEST_EINVAL;
        profile = argument & SYLE_GUEST_CREATE_PROFILE_MASK;
#endif
        bool valid_profile = profile == SYLE_GUEST_BOOT_PROFILE;
#ifdef SYLE_M2_NESTED
        valid_profile |= profile == SYLE_GUEST_NESTED_BOOT_PROFILE;
#endif
        if (handle || !valid_profile) return -SYLE_GUEST_EINVAL;
        if (!state.configured) return -SYLE_GUEST_ENOTSUP;
        if (state.state != SYLE_GUEST_EMPTY) return -SYLE_GUEST_EBUSY;
        if (state.generation == INT64_MAX) return -SYLE_GUEST_EEXHAUSTED;
        state.handle = ++state.generation;
        state.state = SYLE_GUEST_READY;
        if (state.backend.prepare(state.context, argument)) {
            state.state = SYLE_GUEST_QUARANTINED;
            if (dispose(state)) return -SYLE_GUEST_EQUARANTINED;
            return -SYLE_GUEST_EBACKEND;
        }
        return static_cast<int64_t>(state.handle);
    }
    if (operation == SYLE_GUEST_CONSOLE_SEND ? argument > 255 : argument != 0)
        return -SYLE_GUEST_EINVAL;
    if (!state.configured) return -SYLE_GUEST_ENOTSUP;
    if (operation == SYLE_GUEST_REAP) {
        if (handle) return -SYLE_GUEST_EINVAL;
        return state.state == SYLE_GUEST_EMPTY ? 0 : dispose(state);
    }
    if (!handle || handle != state.handle || state.state == SYLE_GUEST_EMPTY)
        return -SYLE_GUEST_ENOENT;
    if (operation == SYLE_GUEST_STATUS) return state.state;
    if (operation == SYLE_GUEST_DESTROY) return dispose(state);
    if (state.state == SYLE_GUEST_QUARANTINED) return -SYLE_GUEST_EQUARANTINED;
    if (operation == SYLE_GUEST_CONSOLE_SPACE) {
        if (state.state != SYLE_GUEST_RUNNING) return -SYLE_GUEST_ESTATE;
        if (!state.backend.console_space) return -SYLE_GUEST_ENOTSUP;
        int available = state.backend.console_space(state.context);
        return available > 16 ? -SYLE_GUEST_EBACKEND : available;
    }
    if (operation == SYLE_GUEST_CONSOLE_SEND)
        return state.backend.console_send ?
            state.backend.console_send(state.context, static_cast<uint8_t>(argument)) :
            -SYLE_GUEST_ENOTSUP;
    if (operation == SYLE_GUEST_CONSOLE_RECV)
        return state.backend.console_recv ? state.backend.console_recv(state.context) :
            -SYLE_GUEST_ENOTSUP;
    if (operation == SYLE_GUEST_START || operation == SYLE_GUEST_STEP) {
        if (operation == SYLE_GUEST_STEP ? state.state != SYLE_GUEST_RUNNING :
            (state.state != SYLE_GUEST_READY && state.state != SYLE_GUEST_STOPPED &&
             state.state != SYLE_GUEST_POWERED_OFF))
            return -SYLE_GUEST_ESTATE;
        if (logical && operation == SYLE_GUEST_STEP) {
            for (unsigned i=0;i<SYLE_GUEST_MAX_VCPUS;++i)
                if (auto* cpu=logical->cpu(i); cpu && cpu->stopped()) return -SYLE_GUEST_ESTATE;
        }
        if (logical && operation == SYLE_GUEST_START) {
            for (unsigned i=0;i<SYLE_GUEST_MAX_VCPUS;++i) {
                auto* cpu=logical->cpu(i);
                if (cpu && !cpu->resume()) {
                    for (unsigned j=0;j<SYLE_GUEST_MAX_VCPUS;++j)
                        if (auto* other=logical->cpu(j)) other->request_stop();
                    state.state=SYLE_GUEST_QUARANTINED;
                    return -SYLE_GUEST_EQUARANTINED;
                }
            }
        }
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
    if (state.state == SYLE_GUEST_STOPPED) return 0;
    if (state.state != SYLE_GUEST_RUNNING) return -SYLE_GUEST_ESTATE;
    if (state.backend.stop(state.context)) {
        state.state = SYLE_GUEST_QUARANTINED;
        return -SYLE_GUEST_EQUARANTINED;
    }
    state.state = SYLE_GUEST_STOPPED;
    if (logical) for (unsigned i=0;i<SYLE_GUEST_MAX_VCPUS;++i)
        if (auto* cpu=logical->cpu(i)) cpu->request_stop();
    return 0;
}

int64_t vm::call_legacy(guest_control& state, uint64_t caller, uint64_t operation,
                        uint64_t handle, uint64_t argument) noexcept {
    if (!caller || caller != state.manager) return -SYLE_GUEST_EPERM;
    if (state.busy) return -SYLE_GUEST_EBUSY;
    detail::busy_scope busy(state.busy);
    return call_locked(state, operation, handle, argument);
}

int64_t vm::call(uint64_t caller, uint64_t operation,
                 uint64_t handle, uint64_t argument) noexcept {
    if (!caller || caller != _state.manager) return -SYLE_GUEST_EPERM;
    if (_state.busy) return -SYLE_GUEST_EBUSY;
    detail::busy_scope busy(_state.busy);
    return call_locked(_state, operation, handle, argument, this);
}

int64_t vm::owner_exit_legacy(guest_control& state, uint64_t caller) noexcept {
    if (!caller || caller != state.manager) return -SYLE_GUEST_EPERM;
    if (state.busy) return -SYLE_GUEST_EBUSY;
    int64_t result;
    {
        detail::busy_scope busy(state.busy);
        result = state.state == SYLE_GUEST_EMPTY ? 0 : dispose(state);
    }
    if (!result) state.manager = 0;
    return result;
}

int64_t vm::owner_exit(uint64_t caller) noexcept {
    return owner_exit_legacy(_state, caller);
}

} // namespace syle

extern "C" void syle_vm_initialize(guest_control* state, uint64_t manager,
                                    const guest_backend* backend, void* context) {
    if (state) syle::vm::initialize_legacy(*state, manager, backend, context);
}

extern "C" int64_t syle_vm_call(guest_control* state, uint64_t caller,
    uint64_t operation, uint64_t handle, uint64_t argument) {
    return state ? syle::vm::call_legacy(*state, caller, operation, handle, argument) :
        -SYLE_GUEST_EINVAL;
}

extern "C" int64_t syle_vm_owner_exit(guest_control* state, uint64_t caller) {
    return state ? syle::vm::owner_exit_legacy(*state, caller) : -SYLE_GUEST_EINVAL;
}
