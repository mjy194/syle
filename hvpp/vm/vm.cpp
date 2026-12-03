#include "vm.hpp"

#include <limits.h>

#include "../support/busy_scope.hpp"

namespace syle {

    vm::~vm() noexcept {
        if (_state.busy || _state.state != SYLE_GUEST_EMPTY)
            __builtin_trap();
    }

    void vm::initialize(uint64_t manager, const guest_backend *backend, void *context) noexcept {
        _state = {};
        _state.manager = manager;
        _state.context = context;
        if (backend && backend->prepare && backend->start && backend->stop && backend->release && manager) {
            _state.backend = *backend;
            _state.configured = true;
        }
    }

    int64_t vm::dispose() noexcept {
        if (_state.state == SYLE_GUEST_RUNNING || _state.state == SYLE_GUEST_QUARANTINED) {
            if (_state.backend.stop(_state.context)) {
                _state.state = SYLE_GUEST_QUARANTINED;
                return -SYLE_GUEST_EQUARANTINED;
            }
            // A failed clock cannot resume, but must not permanently prevent
            // resource cleanup on a subsequent dispose retry.
            if (_clock.started() && !_clock.paused() && !_clock.failed() && !_clock.pause()) {
                _state.state = SYLE_GUEST_QUARANTINED;
                return -SYLE_GUEST_EQUARANTINED;
            }
            _state.state = SYLE_GUEST_STOPPED;
        }
        if (_state.backend.release(_state.context)) {
            _state.state = SYLE_GUEST_QUARANTINED;
            return -SYLE_GUEST_EQUARANTINED;
        }
        _clock.reset();
        _devices = nullptr;
        _state.state = SYLE_GUEST_EMPTY;
        _state.handle = 0;
        return 0;
    }

    int64_t vm::call_locked(uint64_t operation, uint64_t handle, uint64_t argument) noexcept {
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

            if (handle || !valid_profile)
                return -SYLE_GUEST_EINVAL;
            if (!_state.configured)
                return -SYLE_GUEST_ENOTSUP;
            if (_state.state != SYLE_GUEST_EMPTY)
                return -SYLE_GUEST_EBUSY;
            if (_state.generation == INT64_MAX)
                return -SYLE_GUEST_EEXHAUSTED;
            _state.handle = ++_state.generation;
            _state.state = SYLE_GUEST_READY;
            if (_state.backend.prepare(_state.context, argument)) {
                _state.state = SYLE_GUEST_QUARANTINED;
                if (dispose())
                    return -SYLE_GUEST_EQUARANTINED;
                return -SYLE_GUEST_EBACKEND;
            }
            return static_cast<int64_t>(_state.handle);
        }
        if (operation == SYLE_GUEST_CONSOLE_SEND ? argument > 255 : argument != 0)
            return -SYLE_GUEST_EINVAL;
        if (!_state.configured)
            return -SYLE_GUEST_ENOTSUP;
        if (operation == SYLE_GUEST_REAP) {
            if (handle)
                return -SYLE_GUEST_EINVAL;
            return _state.state == SYLE_GUEST_EMPTY ? 0 : dispose();
        }
        if (!handle || handle != _state.handle || _state.state == SYLE_GUEST_EMPTY)
            return -SYLE_GUEST_ENOENT;
        if (operation == SYLE_GUEST_STATUS)
            return _state.state;
        if (operation == SYLE_GUEST_DESTROY)
            return dispose();
        if (_state.state == SYLE_GUEST_QUARANTINED)
            return -SYLE_GUEST_EQUARANTINED;
        if (operation == SYLE_GUEST_CONSOLE_SPACE) {
            if (_state.state != SYLE_GUEST_RUNNING)
                return -SYLE_GUEST_ESTATE;
            if (!_state.backend.console_space)
                return -SYLE_GUEST_ENOTSUP;
            int available = _state.backend.console_space(_state.context);
            return available > 16 ? -SYLE_GUEST_EBACKEND : available;
        }
        if (operation == SYLE_GUEST_CONSOLE_SEND)
            return _state.backend.console_send
                       ? _state.backend.console_send(_state.context, static_cast<uint8_t>(argument))
                       : -SYLE_GUEST_ENOTSUP;
        if (operation == SYLE_GUEST_CONSOLE_RECV)
            return _state.backend.console_recv ? _state.backend.console_recv(_state.context) : -SYLE_GUEST_ENOTSUP;
        if (operation == SYLE_GUEST_START || operation == SYLE_GUEST_STEP) {
            if (operation == SYLE_GUEST_STEP
                    ? _state.state != SYLE_GUEST_RUNNING
                    : (_state.state != SYLE_GUEST_READY && _state.state != SYLE_GUEST_STOPPED &&
                       _state.state != SYLE_GUEST_POWERED_OFF))
                return -SYLE_GUEST_ESTATE;
            if (operation == SYLE_GUEST_STEP) {
                for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i)
                    if (auto *c = cpu(i); c && c->stopped())
                        return -SYLE_GUEST_ESTATE;
            }
            if (operation == SYLE_GUEST_START) {
                for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i) {
                    auto *c = cpu(i);
                    if (c && !c->resume()) {
                        for (unsigned j = 0; j < SYLE_GUEST_MAX_VCPUS; ++j)
                            if (auto *other = cpu(j))
                                other->request_stop();
                        _state.state = SYLE_GUEST_QUARANTINED;
                        return -SYLE_GUEST_EQUARANTINED;
                    }
                }
            }
            if (operation == SYLE_GUEST_START && _clock.started() && _clock.paused()) {
                if (!_clock.resume()) {
                    for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i)
                        if (auto *c = cpu(i))
                            c->request_stop();
                    _state.state = SYLE_GUEST_QUARANTINED;
                    return -SYLE_GUEST_EQUARANTINED;
                }
            }
            int result = _state.backend.start(_state.context);
            if (result == SYLE_GUEST_POWERED_OFF) {
                _state.state = SYLE_GUEST_POWERED_OFF;
                return result;
            }
            if (result) {
                _state.state = SYLE_GUEST_QUARANTINED;
                return -SYLE_GUEST_EBACKEND;
            }
            _state.state = SYLE_GUEST_RUNNING;
            return 0;
        }
        if (_state.state == SYLE_GUEST_STOPPED)
            return 0;
        if (_state.state != SYLE_GUEST_RUNNING)
            return -SYLE_GUEST_ESTATE;
        if (_state.backend.stop(_state.context)) {
            _state.state = SYLE_GUEST_QUARANTINED;
            return -SYLE_GUEST_EQUARANTINED;
        }
        for (unsigned i = 0; i < SYLE_GUEST_MAX_VCPUS; ++i)
            if (auto *c = cpu(i))
                c->request_stop();
        if (_clock.started() && !_clock.paused() && !_clock.pause()) {
            _state.state = SYLE_GUEST_QUARANTINED;
            return -SYLE_GUEST_EQUARANTINED;
        }
        _state.state = SYLE_GUEST_STOPPED;
        return 0;
    }

    int64_t vm::call(uint64_t caller, uint64_t operation, uint64_t handle, uint64_t argument) noexcept {
        if (!caller || caller != _state.manager)
            return -SYLE_GUEST_EPERM;
        if (_state.busy)
            return -SYLE_GUEST_EBUSY;
        detail::busy_scope busy(_state.busy);
        return call_locked(operation, handle, argument);
    }

    int64_t vm::owner_exit(uint64_t caller) noexcept {
        if (!caller || caller != _state.manager)
            return -SYLE_GUEST_EPERM;
        if (_state.busy)
            return -SYLE_GUEST_EBUSY;
        int64_t result;
        {
            detail::busy_scope busy(_state.busy);
            result = _state.state == SYLE_GUEST_EMPTY ? 0 : dispose();
        }
        if (!result)
            _state.manager = 0;
        return result;
    }

}  // namespace syle
