#ifndef SYLE_VM_EXIT_DISPATCH_HPP
#define SYLE_VM_EXIT_DISPATCH_HPP

#include "../hv/backend_ops.hpp"
#include "../support/atomic_tx_guard.hpp"
#include "exit_dispatch.h"

namespace syle {

    enum class slice_outcome : uint8_t { continue_run = 0, pause_spin, powered_off, reset_requested, faulted, yielded };

    /* SMP-safe, reentry-guarded, fail-closed VM-exit router.
     * Vendor-neutral and nested-opaque: hardware exit reasons are normalized via hv_backend_ops::classify_exit. */
    class exit_dispatcher final {
        public:
            exit_dispatcher() noexcept = default;
            exit_dispatcher(const exit_dispatcher &) = delete;
            exit_dispatcher &operator=(const exit_dispatcher &) = delete;
            exit_dispatcher(exit_dispatcher &&) = delete;
            exit_dispatcher &operator=(exit_dispatcher &&) = delete;

            [[nodiscard]] bool bind(const vm_exit_handlers &handlers,
                                    const hv_backend_ops *backend = nullptr) noexcept {
                if (_tx.is_busy() || _tx.is_failed())
                    return false;
                if (_bound)
                    return same_handlers(handlers) && _backend == backend;
                _handlers = handlers;
                _backend = backend;
                _bound = true;
                return true;
            }

            void reset() noexcept {
                if (_tx.is_busy()) {
                    _tx.latch_failed();
                    return;
                }
                _handlers = {};
                _backend = nullptr;
                _bound = false;
                _tx.reset();
            }

            [[nodiscard]] vm_exit_action dispatch(const vm_exit_info &info) noexcept;

            [[nodiscard]] bool bound() const noexcept {
                return _bound;
            }

            [[nodiscard]] const hv_backend_ops *backend() const noexcept {
                return _backend;
            }

            [[nodiscard]] bool failed() const noexcept {
                return _tx.is_failed();
            }

            static constexpr slice_outcome to_slice_outcome(vm_exit_action action) noexcept {
                switch (action) {
                    case VM_EXIT_CONTINUE:
                        return slice_outcome::continue_run;
                    case VM_EXIT_YIELD:
                        return slice_outcome::yielded;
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
            bool same_handlers(const vm_exit_handlers &h) const noexcept {
                return _handlers.ctx == h.ctx && _handlers.on_io == h.on_io && _handlers.on_mmio == h.on_mmio &&
                       _handlers.on_cpuid == h.on_cpuid && _handlers.on_rdmsr == h.on_rdmsr &&
                       _handlers.on_wrmsr == h.on_wrmsr && _handlers.on_cr_access == h.on_cr_access &&
                       _handlers.on_hlt == h.on_hlt && _handlers.on_pause == h.on_pause &&
                       _handlers.on_exception == h.on_exception && _handlers.on_external_irq == h.on_external_irq &&
                       _handlers.on_irq_window == h.on_irq_window &&
                       _handlers.on_preemption_timer == h.on_preemption_timer &&
                       _handlers.on_fallback == h.on_fallback && _handlers.on_invlpg == h.on_invlpg &&
                       _handlers.on_rdpmc == h.on_rdpmc && _handlers.on_rdtsc == h.on_rdtsc &&
                       _handlers.on_dr_access == h.on_dr_access && _handlers.on_wbinvd == h.on_wbinvd &&
                       _handlers.on_xsetbv == h.on_xsetbv && _handlers.on_vmx_instruction == h.on_vmx_instruction &&
                       _handlers.on_monitor_trap == h.on_monitor_trap &&
                       _handlers.on_tpr_threshold == h.on_tpr_threshold;
            }

            vm_exit_handlers _handlers{};
            const hv_backend_ops *_backend{};
            detail::atomic_tx_state _tx{};
            bool _bound{};
    };

}  // namespace syle
#endif /* SYLE_VM_EXIT_DISPATCH_HPP */
