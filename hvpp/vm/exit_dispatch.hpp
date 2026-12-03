#ifndef SYLE_VM_EXIT_DISPATCH_HPP
#define SYLE_VM_EXIT_DISPATCH_HPP

#include "../support/atomic_tx_guard.hpp"
#include "exit_dispatch.h"

namespace syle {

    enum class slice_outcome : uint8_t { continue_run = 0, pause_spin, powered_off, reset_requested, faulted };

    /* SMP-safe, reentry-guarded, fail-closed VM-exit router decoupled from platform runners. */
    class exit_dispatcher final {
        public:
            exit_dispatcher() noexcept = default;
            exit_dispatcher(const exit_dispatcher &) = delete;
            exit_dispatcher &operator=(const exit_dispatcher &) = delete;
            exit_dispatcher(exit_dispatcher &&) = delete;
            exit_dispatcher &operator=(exit_dispatcher &&) = delete;

            [[nodiscard]] bool bind(const vm_exit_handlers &handlers) noexcept {
                if (_tx.is_busy() || _tx.is_failed() || _bound)
                    return false;
                _handlers = handlers;
                _bound = true;
                return true;
            }

            void reset() noexcept {
                if (_tx.is_busy()) {
                    _tx.latch_failed();
                    return;
                }
                _handlers = {};
                _bound = false;
                _tx.reset();
            }

            [[nodiscard]] vm_exit_action dispatch(const vm_exit_info &info) noexcept;

            [[nodiscard]] bool bound() const noexcept {
                return _bound;
            }

            [[nodiscard]] bool failed() const noexcept {
                return _tx.is_failed();
            }

            static constexpr slice_outcome to_slice_outcome(vm_exit_action action) noexcept {
                switch (action) {
                    case VM_EXIT_CONTINUE:
                    case VM_EXIT_YIELD:
                        return slice_outcome::continue_run;
                    case VM_EXIT_PAUSE_BACKOFF:
                        return slice_outcome::pause_spin;
                    case VM_EXIT_POWER_OFF:
                        return slice_outcome::powered_off;
                    case VM_EXIT_RESET:
                        return slice_outcome::reset_requested;
                    case VM_EXIT_UNHANDLED:
                    case VM_EXIT_FAULT:
                    default:
                        return slice_outcome::faulted;
                }
            }

        private:
            vm_exit_handlers _handlers{};
            detail::atomic_tx_state _tx{};
            bool _bound{};
    };

}  // namespace syle
#endif /* SYLE_VM_EXIT_DISPATCH_HPP */
