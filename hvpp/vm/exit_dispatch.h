#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "../hv/abi/cpu_exit.h"

#ifdef __cplusplus
extern "C++" {
    extern "C" {
#endif

    enum syle_vmx_exit_reason {
        SYLE_EXIT_EXCEPTION_NMI = 0,
        SYLE_EXIT_EXTERNAL_IRQ = 1,
        SYLE_EXIT_TRIPLE_FAULT = 2,
        SYLE_EXIT_IRQ_WINDOW = 7,
        SYLE_EXIT_CPUID = 10,
        SYLE_EXIT_HLT = 12,
        SYLE_EXIT_INVLPG = 14,
        SYLE_EXIT_RDPMC = 15,
        SYLE_EXIT_RDTSC = 16,
        SYLE_EXIT_VMCALL = 18,
        SYLE_EXIT_CR_ACCESS = 28,
        SYLE_EXIT_DR_ACCESS = 29,
        SYLE_EXIT_IO_INSN = 30,
        SYLE_EXIT_RDMSR = 31,
        SYLE_EXIT_WRMSR = 32,
        SYLE_EXIT_MONITOR_TRAP = 37,
        SYLE_EXIT_PAUSE = 40,
        SYLE_EXIT_TPR_THRESHOLD = 43,
        SYLE_EXIT_EPT_VIOLATION = 48,
        SYLE_EXIT_EPT_MISCONFIG = 49,
        SYLE_EXIT_PREEMPTION_TIMER = 52,
        SYLE_EXIT_WBINVD = 54,
        SYLE_EXIT_XSETBV = 55
    };

    enum vm_exit_action {
        VM_EXIT_CONTINUE = 0,
        VM_EXIT_PAUSE_BACKOFF,
        VM_EXIT_YIELD,
        VM_EXIT_POWER_OFF,
        VM_EXIT_RESET,
        VM_EXIT_UNHANDLED,
        VM_EXIT_FAULT
    };

    struct vm_exit_info {
            uint32_t cpu_id; /* Logical vCPU. */
            uint32_t reason;
            uint64_t qualification;
            uint64_t rip;
            uint32_t insn_len;
            uint64_t guest_gpa;
            uint64_t guest_gla;
            uint64_t guest_rflags;
            uint64_t vmcs;
            uint32_t valid;
            uint32_t owner_cpu;               /* Pinned physical executor, used for reentry detection. */
            uint32_t vectoring, interruption; /* Valid only with CPU_EXIT_EVENTS. */
    };

    struct vm_exit_receipt {
            uint32_t reason, vectoring, interruption;
    };

    /* Exit evidence belongs to this logical CPU and VMCS, before any reentry. */
    static inline bool vm_exit_receipt_read(const struct vm_exit_info *info, uint32_t cpu_id, uint64_t vmcs,
                                            struct vm_exit_receipt *out) {
        if (!out)
            return false;
        const struct vm_exit_receipt empty = {0, 0, 0};
        *out = empty;
        if (!info || !vmcs || info->cpu_id != cpu_id || info->vmcs != vmcs ||
            (info->valid & (CPU_EXIT_BASIC | CPU_EXIT_EVENTS)) != (CPU_EXIT_BASIC | CPU_EXIT_EVENTS) ||
            (info->reason & (1u << 31)))
            return false;
        out->reason = info->reason;
        out->vectoring = info->vectoring;
        out->interruption = info->interruption;
        return true;
    }

    typedef enum vm_exit_action (*vm_exit_handler_fn)(void *ctx, const struct vm_exit_info *info);

    struct vm_exit_handlers {
            void *ctx;
            vm_exit_handler_fn on_io;
            vm_exit_handler_fn on_mmio;
            vm_exit_handler_fn on_cpuid;
            vm_exit_handler_fn on_rdmsr;
            vm_exit_handler_fn on_wrmsr;
            vm_exit_handler_fn on_cr_access;
            vm_exit_handler_fn on_hlt;
            vm_exit_handler_fn on_pause;
            vm_exit_handler_fn on_exception;
            vm_exit_handler_fn on_external_irq;
            vm_exit_handler_fn on_irq_window;
            vm_exit_handler_fn on_preemption_timer;
            vm_exit_handler_fn on_fallback;
            vm_exit_handler_fn on_invlpg;
            vm_exit_handler_fn on_rdpmc;
            vm_exit_handler_fn on_rdtsc;
            vm_exit_handler_fn on_dr_access;
            vm_exit_handler_fn on_wbinvd;
            vm_exit_handler_fn on_xsetbv;
            vm_exit_handler_fn on_vmx_instruction;
            vm_exit_handler_fn on_monitor_trap;
            vm_exit_handler_fn on_tpr_threshold;
    };

    /* Stateless table-driven VM-exit dispatch for C runtime adapters. */
    enum vm_exit_action syle_vm_dispatch_exit(const struct vm_exit_handlers *handlers, const struct vm_exit_info *info);

#ifdef __cplusplus
    }
#endif

#ifdef __cplusplus
#include "../hv/abi/backend_ops.hpp"
#include "../support/atomic_tx_guard.hpp"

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
                                    const abi::hv_backend_ops *backend = nullptr) noexcept {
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

            [[nodiscard]] const abi::hv_backend_ops *backend() const noexcept {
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
            const abi::hv_backend_ops *_backend{};
            detail::atomic_tx_state _tx{};
            bool _bound{};
    };

}  // namespace syle
}
#endif /* __cplusplus */
